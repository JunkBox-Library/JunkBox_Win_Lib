/**
@brief    オーディオストリーム
@file     WinAudioStream.cpp
@version  0.9
@date     2013 1/7
@author   Fumi.Iseki

@attention
Original Sample is KinectAudioStream.cpp (Kinect Developer Toolkit)
*/

#include  "WinBaseLib.h"
#include  "WinAudioStream.h"

#include  <strsafe.h>       // StringCch
#include  <limits.h>        // INT_MAX
#include  <uuids.h>         // FORMAT_WaveFormatEx
#include  <new>             // std::nothrow


#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include  <math.h>


using namespace jbxl;
using namespace jbxwl;



////////////////////////////////////////////////////////////////////////////////////
// WAVEFORMATEX の検査と複製

/*
static WAVEFORMATEX*  _dup_waveformat(const WAVEFORMATEX* fmt, size_t avail)

fmt を追加フォーマット情報（cbSize バイト）を含めて複製する．要 ::free()．

PCM (WAVE_FORMAT_PCM) では cbSize は無視される仕様なので，固定長部分だけを複製し cbSize=0 とする．
それ以外の形式では sizeof(WAVEFORMATEX)+cbSize バイトが avail 以内に存在しなければならない．

@param  fmt    元のフォーマット．
@param  avail  fmt から参照可能なバイト数．呼び出し側が渡した構造体のように不明な場合は (size_t)-1．
@retval NULL   不正なフォーマット（チャンネル数，サンプリング周波数，ブロック長が 0，領域不足）または確保失敗．
*/
static WAVEFORMATEX*  _dup_waveformat(const WAVEFORMATEX* fmt, size_t avail)
{
    if (fmt==NULL || avail<sizeof(WAVEFORMATEX)) return NULL;
    if (fmt->nChannels==0 || fmt->nSamplesPerSec==0 || fmt->nBlockAlign==0) return NULL;

    size_t extra = 0;
    if (fmt->wFormatTag!=WAVE_FORMAT_PCM) extra = fmt->cbSize;
    size_t total = sizeof(WAVEFORMATEX) + extra;
    if (total>avail) return NULL;

    WAVEFORMATEX* dup = (WAVEFORMATEX*)malloc(total);
    if (dup==NULL) return NULL;
    memcpy(dup, fmt, total);
    if (fmt->wFormatTag==WAVE_FORMAT_PCM) dup->cbSize = 0;

    return dup;
}


/*
static WAVEFORMATEX*  _get_media_waveformat(IMediaObject* pObj)

メディアオブジェクトの現在の出力形式を取得し，検査した上で複製する．要 ::free()．
取得したメディアタイプは必ず MoFreeMediaType() で解放する．
*/
static WAVEFORMATEX*  _get_media_waveformat(IMediaObject* pObj)
{
    if (pObj==NULL) return NULL;

    DMO_MEDIA_TYPE media;
    memset(&media, 0, sizeof(media));
    HRESULT hr = pObj->GetOutputCurrentType(0, &media);
    if (FAILED(hr)) return NULL;

    WAVEFORMATEX* fmt = NULL;
    if (media.formattype==FORMAT_WaveFormatEx && media.pbFormat!=NULL && media.cbFormat>=sizeof(WAVEFORMATEX)) {
        fmt = _dup_waveformat((WAVEFORMATEX*)media.pbFormat, (size_t)media.cbFormat);
    }
    MoFreeMediaType(&media);

    return fmt;
}



////////////////////////////////////////////////////////////////////////////////////
// キャプチャコンテキスト
//
// キャプチャスレッドと読み出し側 (Read) が共有する資源．参照カウントを持ち，
// CWinAudioStream とキャプチャスレッドがそれぞれ 1つずつ参照する（Read() も実行中は参照する）．
// 最後に参照を手放した側が解放する．キャプチャスレッドは CWinAudioStream 自体には触れない．

static const UINT   _MaxReadBuffers  = 20;          // キャプチャ用バッファの数
static const DWORD  _StopWaitMsec    = 10000;       // stopCapture() がスレッドの終了を待つ時間 (ms)


// セッションごとの読み出しバイト数．コンテキストと CWinAudioStream（停止後の Seek() 用）が参照する．
// 64bit の値を Interlocked 操作で扱う（Win32 でも InterlockedCompareExchange64 により原子的）．
struct jbxwl::WinAudioReadCounter
{
    volatile LONG       ref;
    volatile LONGLONG   count;
};


static WinAudioReadCounter*  _cnt_create(void)
{
    WinAudioReadCounter* cnt = new (std::nothrow) WinAudioReadCounter;
    if (cnt==NULL) return NULL;
    cnt->ref   = 1;
    cnt->count = 0;
    return cnt;
}


static void  _cnt_addref(WinAudioReadCounter* cnt)
{
    if (cnt!=NULL) InterlockedIncrement(&cnt->ref);
}


static void  _cnt_release(WinAudioReadCounter* cnt)
{
    if (cnt!=NULL && InterlockedDecrement(&cnt->ref)==0) delete cnt;
}


static void  _cnt_add(WinAudioReadCounter* cnt, LONGLONG n)
{
    if (cnt!=NULL && n>0) InterlockedExchangeAdd64(&cnt->count, n);
}


static LONGLONG  _cnt_get(WinAudioReadCounter* cnt)
{
    if (cnt==NULL) return 0;
    return InterlockedCompareExchange64(&cnt->count, 0, 0);
}



struct jbxwl::WinAudioCaptureContext
{
    volatile LONG       ref;
    CRITICAL_SECTION    lock;           // 以下のバッファ類を保護する
    HANDLE              hStop;          // 手動リセット．停止中（またはスレッドの異常終了後）はシグナル状態
    HANDLE              hDataReady;     // 自動リセット
    HANDLE              hStartGate;     // 手動リセット．startCapture() の準備（ハンドルの複製）が終わるまでスレッドを待たせる
    IMediaObject*       media;          // AddRef 済み
    ULONG               bufferSize;

    MediaBufferStack    stack;          // 空きバッファ
    MediaBufferQueue    queue;          // キャプチャ済み（未読）のバッファ
    CWinMediaBuffer*    writeBuffer;    // スレッドが書き込み中のバッファ
    CWinMediaBuffer*    readBuffer;     // 読み出し中のバッファ
    ULONG               readIndex;
    WinAudioReadCounter* counter;       // このセッションで Read() が読み出したバイト数（Seek() 用）．参照を持つ
};


static void  _ctx_free(WinAudioCaptureContext* ctx)
{
    if (ctx==NULL) return;

    while (!ctx->stack.empty()) { delete ctx->stack.top();   ctx->stack.pop();}
    while (!ctx->queue.empty()) { delete ctx->queue.front(); ctx->queue.pop();}
    if (ctx->writeBuffer!=NULL) delete ctx->writeBuffer;
    if (ctx->readBuffer!=NULL)  delete ctx->readBuffer;

    if (ctx->hStop!=NULL)      CloseHandle(ctx->hStop);
    if (ctx->hDataReady!=NULL) CloseHandle(ctx->hDataReady);
    if (ctx->hStartGate!=NULL) CloseHandle(ctx->hStartGate);
    if (ctx->media!=NULL)      ctx->media->Release();
    _cnt_release(ctx->counter);

    DeleteCriticalSection(&ctx->lock);
    delete ctx;
}


static void  _ctx_addref(WinAudioCaptureContext* ctx)
{
    if (ctx!=NULL) InterlockedIncrement(&ctx->ref);
}


static void  _ctx_release(WinAudioCaptureContext* ctx)
{
    if (ctx!=NULL && InterlockedDecrement(&ctx->ref)==0) _ctx_free(ctx);
}


/*
コンテキストを作成する（参照カウント 1）．バッファを bufsz バイトで _MaxReadBuffers 個用意する．失敗した場合は NULL．
*/
static WinAudioCaptureContext*  _ctx_create(IMediaObject* media, ULONG bufsz)
{
    if (media==NULL || bufsz==0) return NULL;

    WinAudioCaptureContext* ctx = new (std::nothrow) WinAudioCaptureContext;
    if (ctx==NULL) return NULL;

    ctx->ref         = 1;
    ctx->hStop       = NULL;
    ctx->hDataReady  = NULL;
    ctx->hStartGate  = NULL;
    ctx->media       = media;
    ctx->bufferSize  = bufsz;
    ctx->writeBuffer = NULL;
    ctx->readBuffer  = NULL;
    ctx->readIndex   = 0;
    ctx->counter     = NULL;
    InitializeCriticalSection(&ctx->lock);
    media->AddRef();

    BOOL ok = TRUE;
    ctx->hStop      = CreateEvent(NULL, TRUE,  FALSE, NULL);
    ctx->hDataReady = CreateEvent(NULL, FALSE, FALSE, NULL);
    ctx->hStartGate = CreateEvent(NULL, TRUE,  FALSE, NULL);
    ctx->counter    = _cnt_create();
    if (ctx->hStop==NULL || ctx->hDataReady==NULL || ctx->hStartGate==NULL || ctx->counter==NULL) ok = FALSE;

    for (UINT i=0; ok && i<_MaxReadBuffers; i++) {
        CWinMediaBuffer* pMediaBuf = new (std::nothrow) CWinMediaBuffer(bufsz);
        if (pMediaBuf==NULL) { ok = FALSE; break;}
        if (pMediaBuf->getBuffer()==NULL || pMediaBuf->getBuffer()->buf==NULL) {
            delete pMediaBuf;
            ok = FALSE;
            break;
        }
        ctx->stack.push(pMediaBuf);
    }

    if (!ok) {
        _ctx_free(ctx);
        return NULL;
    }
    return ctx;
}


static void  _ctx_back_to_stack(WinAudioCaptureContext* ctx, CWinMediaBuffer* pMediaBuf)
{
    if (pMediaBuf==NULL) return;

    EnterCriticalSection(&ctx->lock);
    pMediaBuf->SetLength(0);
    ctx->stack.push(pMediaBuf);
    LeaveCriticalSection(&ctx->lock);
}


/*
書き込み用のバッファを得る．空きバッファが無い場合は最も古い未読バッファを再利用する．
*/
static CWinMediaBuffer*  _ctx_get_write_buffer(WinAudioCaptureContext* ctx)
{
    CWinMediaBuffer* pMediaBuf = NULL;

    EnterCriticalSection(&ctx->lock);
    if (!ctx->stack.empty()) {
        pMediaBuf = ctx->stack.top();
        ctx->stack.pop();
    }
    else if (!ctx->queue.empty()) {
        pMediaBuf = ctx->queue.front();
        ctx->queue.pop();
    }
    if (pMediaBuf!=NULL) pMediaBuf->SetLength(0);
    LeaveCriticalSection(&ctx->lock);

    return pMediaBuf;
}


static void  _ctx_queue_captured_buffer(WinAudioCaptureContext* ctx, CWinMediaBuffer* pMediaBuf)
{
    EnterCriticalSection(&ctx->lock);
    ctx->queue.push(pMediaBuf);
    SetEvent(ctx->hDataReady);
    LeaveCriticalSection(&ctx->lock);
}


/*
キャプチャしたデータを書き込み用バッファに追記する．バッファが一杯になったらキューに入れ，次のバッファに続きを書く．
空きバッファが無い場合は，_ctx_get_write_buffer() の規則（最も古い未読バッファの再利用）に従う．
キャプチャスレッドだけが呼び出す（writeBuffer はスレッド専用）．
*/
static void  _ctx_queue_captured_data(WinAudioCaptureContext* ctx, BYTE* pData, UINT cbData)
{
    if (pData==NULL || cbData==0) return;

    while (cbData>0) {
        if (ctx->writeBuffer==NULL) ctx->writeBuffer = _ctx_get_write_buffer(ctx);
        if (ctx->writeBuffer==NULL) return;                 // 空きバッファが無い．残りは破棄する

        BYTE* pWriteData  = NULL;
        DWORD cbWriteData = 0;
        DWORD cbMaxLength = 0;

        ctx->writeBuffer->GetBufferAndLength(&pWriteData, &cbWriteData);
        ctx->writeBuffer->GetMaxLength(&cbMaxLength);
        if (pWriteData==NULL || cbMaxLength==0) return;
        if (cbWriteData>cbMaxLength) cbWriteData = cbMaxLength;

        DWORD space = cbMaxLength - cbWriteData;            // 加算によるオーバーフローを避ける
        if (space==0) {
            _ctx_queue_captured_buffer(ctx, ctx->writeBuffer);
            ctx->writeBuffer = NULL;
            continue;
        }

        DWORD cbCopy = (cbData<space) ? cbData : space;
        memcpy(pWriteData + cbWriteData, pData, cbCopy);
        ctx->writeBuffer->SetLength(cbWriteData + cbCopy);
        pData  += cbCopy;
        cbData -= cbCopy;

        if (cbWriteData + cbCopy==cbMaxLength) {
            _ctx_queue_captured_buffer(ctx, ctx->writeBuffer);
            ctx->writeBuffer = NULL;
        }
    }
}


/*
未読のデータを *ppbData に最大 *pcbData バイト読み出す．
@return 読み出し中のバッファが無くなった（次のデータを待つ必要がある）場合 TRUE．
*/
static BOOL  _ctx_read_one_buffer(WinAudioCaptureContext* ctx, BYTE** ppbData, ULONG* pcbData)
{
    EnterCriticalSection(&ctx->lock);

    if (ctx->readBuffer==NULL && !ctx->queue.empty()) {
        ctx->readBuffer = ctx->queue.front();
        ctx->queue.pop();
        ctx->readIndex  = 0;
    }

    if (ctx->readBuffer!=NULL) {
        BYTE* pData = NULL;
        DWORD dwDataLength = 0;
        ctx->readBuffer->GetBufferAndLength(&pData, &dwDataLength);

        ULONG cbToCopy = 0;
        if (pData!=NULL && dwDataLength>ctx->readIndex) cbToCopy = min(dwDataLength-ctx->readIndex, *pcbData);
        if (cbToCopy>0) memcpy(*ppbData, pData+ctx->readIndex, cbToCopy);
        *ppbData = (*ppbData) + cbToCopy;
        *pcbData = (*pcbData) - cbToCopy;
        ctx->readIndex += cbToCopy;

        if (pData==NULL || ctx->readIndex>=dwDataLength) {
            _ctx_back_to_stack(ctx, ctx->readBuffer);
            ctx->readBuffer = NULL;
            ctx->readIndex  = 0;

            if (!ctx->queue.empty()) {
                ctx->readBuffer = ctx->queue.front();
                ctx->queue.pop();
            }
        }
    }
    BOOL empty = (ctx->readBuffer==NULL);

    LeaveCriticalSection(&ctx->lock);
    return empty;
}


/*
キャプチャスレッド．引数はキャプチャコンテキスト（スレッド用の参照を 1つ持った状態で渡す）．
開始ゲートが開くまで待つ（startCapture() がスレッドハンドルを複製するまで終了しないため．CWinThread は自動削除）．
ゲートが開いた時点で停止要求があれば（起動の中止），キャプチャせずに終了する．
終了時に停止状態にして Read() の待機を解放し，書き込み中のバッファを戻してから参照を手放す．
*/
static UINT  _capture_thread(LPVOID pParam)
{
    WinAudioCaptureContext* ctx = (WinAudioCaptureContext*)pParam;
    if (ctx==NULL) return FALSE;

    // 開始ゲート．startCapture() は必ずゲートを開く（起動を中止する場合も停止要求を出してから開く）
    while (WaitForSingleObject(ctx->hStartGate, INFINITE)!=WAIT_OBJECT_0) ::Sleep(10);

    HANDLE  mmHandle = NULL;
    DWORD   mmTaskIndex = 0;
    HRESULT hr = S_OK;
    {
        BYTE* pbOutputBuffer = NULL;
        CWinMediaBuffer outputBuffer(ctx->bufferSize);

        DMO_OUTPUT_DATA_BUFFER OutputBufferStruct = {0};
        OutputBufferStruct.pBuffer = (IMediaBuffer*)&outputBuffer;

        DWORD dwStatus   = 0;
        ULONG cbProduced = 0;
        bool  bContinue  = (outputBuffer.getBuffer()!=NULL && outputBuffer.getBuffer()->buf!=NULL);

        mmHandle = AvSetMmThreadCharacteristics(_T("Audio"), &mmTaskIndex);

        while (bContinue) {
            if (WaitForSingleObject(ctx->hStop, 0)==WAIT_OBJECT_0) break;

            do {
                outputBuffer.clear();
                OutputBufferStruct.dwStatus = 0;

                hr = ctx->media->ProcessOutput(0, 1, &OutputBufferStruct, &dwStatus);
                if (FAILED(hr)) {
                    bContinue = false;
                    break;
                }
                else if (hr==S_FALSE) {
                    cbProduced = 0;
                }
                else {
                    outputBuffer.GetBufferAndLength(&pbOutputBuffer, &cbProduced);
                }

                // Queue にデータを保存
                if (cbProduced>0) _ctx_queue_captured_data(ctx, pbOutputBuffer, cbProduced);

                // 出力が続く (INCOMPLETE) 間も停止要求を確認する
            } while ((OutputBufferStruct.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE) && WaitForSingleObject(ctx->hStop, 0)!=WAIT_OBJECT_0);

            Sleep(10);
        }
    }

    // 異常終了の場合も停止状態にして，Read() で待機しているスレッドを解放する
    SetEvent(ctx->hStop);
    SetEvent(ctx->hDataReady);
    if (mmHandle!=NULL) AvRevertMmThreadCharacteristics(mmHandle);

    // 書き込み途中のバッファを回収する
    EnterCriticalSection(&ctx->lock);
    if (ctx->writeBuffer!=NULL) {
        _ctx_back_to_stack(ctx, ctx->writeBuffer);
        ctx->writeBuffer = NULL;
    }
    LeaveCriticalSection(&ctx->lock);

    _ctx_release(ctx);          // 最後の参照ならここで解放される

    if (FAILED(hr)) return FALSE;
    return TRUE;
}



////////////////////////////////////////////////////////////////////////////////////
// CWinAudioStream

// m_state の値
#define  _AS_STATE_IDLE         0       // キャプチャしていない（スレッドもコンテキストも無い）
#define  _AS_STATE_RUNNING      1       // キャプチャ中（スレッドが異常終了している場合を含む）
#define  _AS_STATE_STOPPING     2       // 停止を要求したが，スレッドの終了をまだ確認できていない


CWinAudioStream::CWinAudioStream(IMediaObject* pObj)
{
    m_cRef              = 1;
    m_pMediaObj         = pObj;

    m_ctx               = NULL;
    m_hCaptureThread    = NULL;
    m_lastCounter       = NULL;
    m_state             = _AS_STATE_IDLE;
    m_inputActive       = 0;

    m_hWave             = NULL;
    m_waveHeaders       = NULL;
    m_outputBufferNum   = 0;
    m_outputBufferIndex = 0;

    m_streamData        = init_Buffer();

    if (m_pMediaObj!=NULL) m_pMediaObj->AddRef();

    InitializeCriticalSection(&m_lock);
    InitializeCriticalSection(&m_ctrl);
}



/**
CWinAudioStream::~CWinAudioStream()

出力を閉じ，キャプチャを停止してから資源を解放する．
キャプチャスレッドの終了を（最大 _StopWaitMsec ミリ秒待っても）確認できなかった場合は，このオブジェクト側の
コンテキストの参照と，終了確認用に複製したスレッドハンドルだけを手放す（ハンドルを閉じてもスレッドは終了しない）．
スレッドが使う資源はコンテキストにあり，スレッドが後で終了すればスレッドがコンテキストを，MFC が CWinThread
（自動削除）を解放する．ここで解放するこのオブジェクトの資源をスレッドが参照することはない．
DMO が永久に戻らずスレッドが終了しない場合は，コンテキストと CWinThread は解放されない（強制終了はしない）．
出力バッファは closeOutput() が安全に解放できなかった場合は解放しない（リークを許容する）．
*/
CWinAudioStream::~CWinAudioStream()
{
    DEBUG_INFO("DESTRUCTOR: CWinAudioStream: START\n");
    //
    closeOutput();
    if (!stopCaptureThread()) {
        EnterCriticalSection(&m_lock);
        WinAudioCaptureContext* ctx = m_ctx;
        HANDLE hThread = m_hCaptureThread;
        m_ctx = NULL;
        m_hCaptureThread = NULL;
        m_state = _AS_STATE_IDLE;
        LeaveCriticalSection(&m_lock);
        if (hThread!=NULL) CloseHandle(hThread);        // 確認用の複製ハンドル．スレッドは終了させない
        _ctx_release(ctx);                              // スレッドの参照が残るので，ここでは解放されない
        DEBUG_ERROR("CWinAudioStream::~CWinAudioStream(): ERROR: capture thread is still running. its context is released by the thread when it exits.\n");
    }
    _cnt_release(m_lastCounter);
    m_lastCounter = NULL;

    free_Buffer(&m_streamData);

    // コンストラクタの AddRef() に対応（キャプチャコンテキストは別に参照を持つ）
    if (m_pMediaObj!=NULL) {
        m_pMediaObj->Release();
        m_pMediaObj = NULL;
    }

    DeleteCriticalSection(&m_ctrl);
    DeleteCriticalSection(&m_lock);

    DEBUG_INFO("DESTRUCTOR: CWinAudioStream: END\n");
}



WinAudioCaptureContext*  CWinAudioStream::acquireContext(void)
{
    EnterCriticalSection(&m_lock);
    WinAudioCaptureContext* ctx = m_ctx;
    _ctx_addref(ctx);
    LeaveCriticalSection(&m_lock);

    return ctx;
}



BOOL  CWinAudioStream::IsCapturing(void)
{
    WinAudioCaptureContext* ctx = acquireContext();
    if (ctx==NULL) return FALSE;

    BOOL ret = (WaitForSingleObject(ctx->hStop, 0)!=WAIT_OBJECT_0);
    _ctx_release(ctx);
    return ret;
}



/*
BOOL  CWinAudioStream::reapThread(DWORD wait)

m_ctrl を取得した状態で呼び出す．キャプチャスレッドの終了を最大 wait ミリ秒待ち，終了していれば
確認用のスレッドハンドルを閉じ（CWinThread は自動削除済み），このオブジェクト側のコンテキストの参照を手放して IDLE にする．
読み出し中のバッファには触れない（Read() の実行中ならその参照が残り，読み出しを終えてから解放される）．
終了したセッションの読み出しバイト数は m_lastCounter で参照を続ける（遅れて終わった Read() の分も反映される）．

@retval TRUE   スレッドが終了していた（またはスレッドが無い）．IDLE になった．
@retval FALSE  スレッドがまだ終了していない（または待機に失敗した）．状態とコンテキストは保持する．
*/
BOOL  CWinAudioStream::reapThread(DWORD wait)
{
    if (m_hCaptureThread!=NULL) {
        DWORD ret = WaitForSingleObject(m_hCaptureThread, wait);
        if (ret!=WAIT_OBJECT_0) {
            if (ret==WAIT_FAILED) DEBUG_ERROR("CWinAudioStream::reapThread(): ERROR: failed to wait for capture thread!!\n");
            return FALSE;
        }
    }

    EnterCriticalSection(&m_lock);
    WinAudioCaptureContext* ctx = m_ctx;
    HANDLE hThread = m_hCaptureThread;
    WinAudioReadCounter* old = m_lastCounter;
    m_ctx = NULL;
    m_hCaptureThread = NULL;
    m_state = _AS_STATE_IDLE;
    m_lastCounter = NULL;
    if (ctx!=NULL) {
        _cnt_addref(ctx->counter);
        m_lastCounter = ctx->counter;                   // 終了したセッションの読み出しバイト数
    }
    LeaveCriticalSection(&m_lock);

    if (hThread!=NULL) CloseHandle(hThread);
    _cnt_release(old);
    _ctx_release(ctx);
    return TRUE;
}



/**
BOOL  CWinAudioStream::startCapture(WAVEFORMATEX* fmt)

キャプチャを開始する．fmt が NULL の場合はメディアオブジェクトの現在の出力形式を使用する．
キャプチャにはメディアオブジェクトが必要なので，fmt を指定してもメディアオブジェクトが NULL なら失敗する．

startCapture() と stopCapture() は直列化される．別のスレッドで stopCapture() が実行中（スレッドの終了待ちを含む）なら，
その処理が終わるまで待ってから判定する（即座に失敗はしない）．
前のキャプチャスレッドの実際の終了を確認できない場合（キャプチャ中，または停止後にスレッドがまだ終了していない場合）は
開始を拒否する（FALSE）．前のスレッドが終了していれば，ここで回収してから開始する．したがって，同じメディアオブジェクトに
対して新旧のスレッドが同時に ProcessOutput() を呼ぶことはない．

スレッドは開始ゲートで待つ状態で作成し，終了確認用にスレッドハンドルを複製してからゲートを開く（CWinThread は自動削除）．
ハンドルの複製に失敗した場合は，停止要求を出してからゲートを開き，スレッドを自分で終了させて資源を回収する（強制終了はしない）．
input() の実行中に読み出し用バッファの大きさを変える必要がある場合も開始を拒否する．

@retval FALSE  メディアオブジェクトが無い，前のスレッドが終了していない，形式が不正，資源の確保やスレッドの起動に失敗した．
*/
BOOL  CWinAudioStream::startCapture(WAVEFORMATEX* fmt)
{
    if (m_pMediaObj==NULL) return FALSE;

    EnterCriticalSection(&m_ctrl);                      // 開始と停止を直列化する

    if (m_state!=_AS_STATE_IDLE) {
        if (!reapThread(0)) {                           // 前のスレッドがまだ動いている
            LeaveCriticalSection(&m_ctrl);
            return FALSE;
        }
    }

    // フォーマット
    WAVEFORMATEX* format = NULL;
    if (fmt!=NULL) format = _dup_waveformat(fmt, (size_t)-1);
    else           format = _get_media_waveformat(m_pMediaObj);
    if (format==NULL) {
        LeaveCriticalSection(&m_ctrl);
        return FALSE;
    }
    unsigned __int64 bufsz = (unsigned __int64)format->nSamplesPerSec*format->nBlockAlign;     // 1秒分
    ::free(format);
    if (bufsz==0 || bufsz>(unsigned __int64)(INT_MAX-1)) {
        LeaveCriticalSection(&m_ctrl);
        return FALSE;
    }

    WinAudioCaptureContext* ctx = _ctx_create(m_pMediaObj, (ULONG)bufsz);
    if (ctx==NULL) {
        LeaveCriticalSection(&m_ctrl);
        return FALSE;
    }

    // 読み出し用バッファ（input() 用）．大きさが変わる場合だけ作り直す．input() の実行中は作り直さない
    BOOL ok = TRUE;
    EnterCriticalSection(&m_lock);
    if (m_streamData.buf==NULL || m_streamData.bufsz!=(int)bufsz) {
        if (m_inputActive>0) {
            DEBUG_ERROR("CWinAudioStream::startCapture(): ERROR: input() is running. cannot resize the buffer.\n");
            ok = FALSE;
        }
        else {
            free_Buffer(&m_streamData);
            m_streamData = make_Buffer((int)bufsz);
            if (m_streamData.buf==NULL) ok = FALSE;
        }
    }
    LeaveCriticalSection(&m_lock);
    if (!ok) {
        _ctx_release(ctx);
        LeaveCriticalSection(&m_ctrl);
        return FALSE;
    }

    // スレッドの作成（スレッド用の参照を渡す）．スレッドは開始ゲートが開くまで待つので，ここではまだ終了しない
    _ctx_addref(ctx);
    CWinThread* thread = AfxBeginThread(_capture_thread, (LPVOID)ctx, THREAD_PRIORITY_NORMAL);
    if (thread==NULL) {
        _ctx_release(ctx);                              // スレッド用
        _ctx_release(ctx);                              // このオブジェクト用
        LeaveCriticalSection(&m_ctrl);
        return FALSE;
    }

    // 終了確認用のハンドルを複製する（CWinThread は自動削除なので，ゲートを開いた後は thread に触れない）
    HANDLE hThread = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), thread->m_hThread, GetCurrentProcess(), &hThread, SYNCHRONIZE, FALSE, 0)) {
        // 起動の中止．スレッドはゲートで待っているので，自動削除を止めてから停止要求とゲートを出し，終了を待つ
        DEBUG_ERROR("CWinAudioStream::startCapture(): ERROR: failed to duplicate thread handle!!\n");
        thread->m_bAutoDelete = FALSE;
        SetEvent(ctx->hStop);
        SetEvent(ctx->hStartGate);
        if (WaitForSingleObject(thread->m_hThread, _StopWaitMsec)==WAIT_OBJECT_0) {
            delete thread;                              // スレッドはコンテキストの参照を手放して終了している
        }
        else {
            DEBUG_ERROR("CWinAudioStream::startCapture(): ERROR: aborted capture thread did not exit. CWinThread is not freed.\n");
        }
        _ctx_release(ctx);                              // このオブジェクト用
        LeaveCriticalSection(&m_ctrl);
        return FALSE;
    }

    EnterCriticalSection(&m_lock);
    m_ctx            = ctx;
    m_hCaptureThread = hThread;
    m_state          = _AS_STATE_RUNNING;
    LeaveCriticalSection(&m_lock);

    SetEvent(ctx->hStartGate);                          // 以後 thread には触れない

    LeaveCriticalSection(&m_ctrl);
    ::Sleep(10);

    return TRUE;
}



/**
void  CWinAudioStream::stopCapture(void)

キャプチャを停止する．処理は stopCaptureThread() を参照．
*/
void  CWinAudioStream::stopCapture(void)
{
    stopCaptureThread();
}



/**
BOOL  CWinAudioStream::stopCaptureThread(void)

キャプチャを停止する．停止を通知し，スレッドの終了を最大 _StopWaitMsec ミリ秒待つ．
読み出し中の Read() は停止イベントにより待機から解放される．

スレッドの終了を確認できた場合は確認用のハンドルを閉じ，このオブジェクト側のコンテキストの参照を手放す
（Read() の実行中ならその終了時に，そうでなければここでコンテキストが解放される）．
確認できなかった場合（タイムアウトや待機の失敗）は，停止要求中 (STOPPING) としてスレッドとコンテキストを保持する．
この間 startCapture() は拒否される．次の stopCapture() または startCapture() でスレッドの終了を確認できれば回収する．
停止していない場合や二重に呼ばれた場合は何もしない（停止要求中なら再度終了を待つ）．
_StopWaitMsec (10秒) はスレッドの終了を待つ時間の上限であり，m_ctrl の取得待ち（並行する startCapture()/stopCapture() の
終了待ち）は含まない．したがって関数全体の実行時間の厳密な上限ではない．

@retval TRUE   スレッドの終了を確認した，またはキャプチャしていなかった．
@retval FALSE  スレッドの終了を確認できなかった．
*/
BOOL  CWinAudioStream::stopCaptureThread(void)
{
    EnterCriticalSection(&m_ctrl);

    if (m_state==_AS_STATE_IDLE) {
        LeaveCriticalSection(&m_ctrl);
        return TRUE;
    }

    WinAudioCaptureContext* ctx = m_ctx;                // IDLE 以外では NULL ではない（m_ctrl により変化しない）
    if (ctx!=NULL) {
        SetEvent(ctx->hStop);                           // 手動リセットなので通知を取りこぼさない
        SetEvent(ctx->hDataReady);
    }
    EnterCriticalSection(&m_lock);
    m_state = _AS_STATE_STOPPING;
    LeaveCriticalSection(&m_lock);

    BOOL done = reapThread(_StopWaitMsec);
    if (!done) {
        DEBUG_ERROR("CWinAudioStream::stopCaptureThread(): ERROR: capture thread did not exit. restart is refused until it exits.\n");
    }

    LeaveCriticalSection(&m_ctrl);
    return done;
}



/**
BOOL  CWinAudioStream::openOutput(ULONG bufcount, WAVEFORMATEX* fmt)

waveOut による出力を開く．fmt が NULL の場合はメディアオブジェクトの現在の出力形式を使用する．
追加フォーマット情報（cbSize）を含めて waveOutOpen() に渡す．

@retval FALSE  既に開いている，bufcount が 0，形式が不正，または資源の確保に失敗した．
*/
BOOL  CWinAudioStream::openOutput(ULONG bufcount, WAVEFORMATEX* fmt)
{
    if (m_hWave!=NULL || m_waveHeaders!=NULL) return FALSE;
    if (bufcount==0) return FALSE;
    if (m_pMediaObj==NULL && fmt==NULL) return FALSE;

    //
    WAVEFORMATEX* format = NULL;
    if (fmt!=NULL) format = _dup_waveformat(fmt, (size_t)-1);
    else           format = _get_media_waveformat(m_pMediaObj);
    if (format==NULL) return FALSE;

    //
    MMRESULT ret = ::waveOutOpen(&m_hWave, WAVE_MAPPER, format, NULL, NULL, 0);
    ::free(format);
    if (ret!=MMSYSERR_NOERROR) {
        m_hWave = NULL;
        return FALSE;
    }

    size_t bufsz = sizeof(WAVEHDR)*(size_t)bufcount;
    if (bufsz/sizeof(WAVEHDR)!=(size_t)bufcount) {      // オーバーフロー
        ::waveOutClose(m_hWave);
        m_hWave = NULL;
        return FALSE;
    }
    m_waveHeaders = (WAVEHDR*)malloc(bufsz);
    if (m_waveHeaders==NULL) {
        ::waveOutClose(m_hWave);
        m_hWave = NULL;
        return FALSE;
    }
    memset(m_waveHeaders, 0, bufsz);
    m_outputBufferNum   = bufcount;
    m_outputBufferIndex = 0;

    for (ULONG i=0; i<m_outputBufferNum; i++) {
        m_waveHeaders[i].lpData  = (LPSTR)malloc(MaxOutputBuffers);
        m_waveHeaders[i].dwUser  = i;
        m_waveHeaders[i].dwFlags = WHDR_DONE;
        if (m_waveHeaders[i].lpData==NULL) {
            closeOutput();
            return FALSE;
        }
    }

    return TRUE;
}



/**
void  CWinAudioStream::closeOutput(void)

waveOutReset() で全てのバッファをドライバから返却させ，ヘッダの準備を解除してから閉じる．
準備の解除やクローズに失敗した場合，ドライバが使用中の可能性があるバッファは解放せずに手放す（リークを許容する）．
*/
void  CWinAudioStream::closeOutput(void)
{
    BOOL safe = TRUE;

    if (m_hWave!=NULL) {
        ::waveOutReset(m_hWave);

        if (m_waveHeaders!=NULL) {
            for (ULONG i=0; i<m_outputBufferNum; i++) {
                if (m_waveHeaders[i].dwFlags & WHDR_PREPARED) {
                    MMRESULT ret = ::waveOutUnprepareHeader(m_hWave, &m_waveHeaders[i], sizeof(WAVEHDR));
                    if (ret!=MMSYSERR_NOERROR) safe = FALSE;
                }
            }
        }

        if (::waveOutClose(m_hWave)!=MMSYSERR_NOERROR) safe = FALSE;
        m_hWave = NULL;
    }

    if (safe) {
        freeOutputHeaders();
    }
    else {
        DEBUG_ERROR("CWinAudioStream::closeOutput(): ERROR: wave buffers may be in use. they are not freed!!\n");
        m_waveHeaders = NULL;
    }
    m_outputBufferNum   = 0;
    m_outputBufferIndex = 0;
}



/**
Buffer  CWinAudioStream::input(void)

キャプチャしたデータを内部の読み出し用バッファ（1秒分）に読み出して返す．返す Buffer は内部バッファを指すので解放しないこと．

@attention 返した Buffer の内容は，次の input() の呼び出し，大きさの異なる形式での startCapture()，または破棄まで有効．
           input() を複数のスレッドから同時に呼び出してはならない（同じ内部バッファに書き込むため）．
           input() の実行中は，startCapture() は内部バッファを作り直さない（大きさを変える必要があれば開始を拒否する）．
*/
Buffer  CWinAudioStream::input(void)
{
    EnterCriticalSection(&m_lock);
    if (m_streamData.buf==NULL) {
        Buffer empty = m_streamData;
        LeaveCriticalSection(&m_lock);
        return empty;
    }
    m_inputActive++;
    unsigned char* ptr = m_streamData.buf;
    ULONG size = (ULONG)m_streamData.bufsz;
    LeaveCriticalSection(&m_lock);

    ULONG len = 0;
    Read((void*)ptr, size, &len);

    EnterCriticalSection(&m_lock);
    m_streamData.vldsz = (int)len;
    m_inputActive--;
    Buffer ret = m_streamData;
    LeaveCriticalSection(&m_lock);

    return ret;
}



void  CWinAudioStream::output(Buffer buf)
{
    if (buf.buf==NULL || buf.vldsz<=0) return;

    Write((const void*)buf.buf, (ULONG)buf.vldsz, NULL);
    return;
}



void  CWinAudioStream::freeOutputHeaders(void)
{
    if (m_waveHeaders==NULL) return;

    for (ULONG i=0; i<m_outputBufferNum; i++) {
        if (m_waveHeaders[i].lpData!=NULL) {
            ::free(m_waveHeaders[i].lpData);
            m_waveHeaders[i].lpData = NULL;
        }
    }
    freeNull(m_waveHeaders);
}




////////////////////////////////////////////////////////////////////////////////////
// IStream methods

/**
キャプチャしたデータを最大 cbBuffer バイト読み出す．データが揃うまで待つ．
キャプチャが停止（またはキャプチャスレッドが異常終了）すると，それまでに読み出した分を返す．
実行中はキャプチャコンテキストの参照を持つので，並行して stopCapture() が呼ばれても資源は解放されない．
*/
STDMETHODIMP  CWinAudioStream::Read(void* pData, ULONG cbBuffer, ULONG *pcbRead)
{
    if (pcbRead==NULL) return E_INVALIDARG;
    *pcbRead = 0;
    if (pData==NULL && cbBuffer>0) return E_INVALIDARG;

    WinAudioCaptureContext* ctx = acquireContext();
    if (ctx==NULL) return S_OK;                         // キャプチャしていない

    ULONG bytesPendingToRead = cbBuffer;                // バッファの残り
    BYTE* ptr = (BYTE*)pData;

    while (bytesPendingToRead>0) {
        BOOL empty = _ctx_read_one_buffer(ctx, &ptr, &bytesPendingToRead);
        if (bytesPendingToRead==0) break;
        if (empty) {
            if (WaitForSingleObject(ctx->hStop, 0)==WAIT_OBJECT_0) break;      // 停止済み
            // データの到着か停止のどちらかを待つ
            HANDLE handles[2] = { ctx->hDataReady, ctx->hStop };
            DWORD  ret = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (ret!=WAIT_OBJECT_0 && ret!=WAIT_OBJECT_0+1) break;
        }
    }
    ULONG bytesRead = cbBuffer - bytesPendingToRead;    // 読み込んだデータ長
    _cnt_add(ctx->counter, (LONGLONG)bytesRead);       // このセッションの読み出しバイト数（新旧のセッションを混ぜない）
    _ctx_release(ctx);

    *pcbRead = bytesRead;

    return S_OK;
}



STDMETHODIMP  CWinAudioStream::Seek(LARGE_INTEGER dlibMove, DWORD dwOrigin, ULARGE_INTEGER *plibNewPosition )
{
    // 現在のセッションの読み出しバイト数（キャプチャしていない場合は最後に終了したセッションの値）を基準にする
    EnterCriticalSection(&m_lock);
    LONGLONG count = _cnt_get((m_ctx!=NULL) ? m_ctx->counter : m_lastCounter);
    LeaveCriticalSection(&m_lock);

    if (plibNewPosition!=NULL) plibNewPosition->QuadPart = (ULONGLONG)count + dlibMove.QuadPart;

    return S_OK;
}



/**
データを waveOut に出力する．出力が開かれていない，データが無効（NULL，0バイト，バッファ長超過），
または次のバッファがまだ再生中の場合は失敗する．
*/
STDMETHODIMP  CWinAudioStream::Write(const void* pbuf, ULONG bufsz, ULONG* pcbWritten)
{
    if (pcbWritten!=NULL) *pcbWritten = 0;
    if (pbuf==NULL || bufsz==0 || bufsz>MaxOutputBuffers) return E_INVALIDARG;
    if (m_hWave==NULL || m_waveHeaders==NULL || m_outputBufferNum==0) return E_FAIL;

    WAVEHDR* header = &m_waveHeaders[m_outputBufferIndex];
    if (header->lpData==NULL) return E_FAIL;
    if (!(header->dwFlags & WHDR_DONE)) return E_FAIL;

    MMRESULT ret = ::waveOutUnprepareHeader(m_hWave, header, sizeof(WAVEHDR));
    if (ret!=MMSYSERR_NOERROR) return E_FAIL;

    header->dwBufferLength = (DWORD)bufsz;
    header->dwFlags = 0;
    memcpy(header->lpData, pbuf, bufsz);

    ret = ::waveOutPrepareHeader(m_hWave, header, sizeof(WAVEHDR));
    if (ret!=MMSYSERR_NOERROR) {
        header->dwFlags = WHDR_DONE;
        return E_FAIL;
    }

    ret = ::waveOutWrite(m_hWave, header, sizeof(WAVEHDR));
    if (ret!=MMSYSERR_NOERROR) {
        ::waveOutUnprepareHeader(m_hWave, header, sizeof(WAVEHDR));
        header->dwFlags = WHDR_DONE;
        return E_FAIL;
    }

    m_outputBufferIndex = (m_outputBufferIndex + 1) % m_outputBufferNum;
    if (pcbWritten!=NULL) *pcbWritten = bufsz;

    return S_OK;
}
