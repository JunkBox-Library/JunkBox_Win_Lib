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
// CWinAudioStream

CWinAudioStream::CWinAudioStream(IMediaObject* pObj)
{
    m_cRef              = 1;
    m_pMediaObj         = pObj;

    m_writeBuffer       = NULL;
    m_readBuffer        = NULL;
    m_readBufferSize    = 0;
    m_readBufferCount   = 0;
    m_readBufferIndex   = 0;
    //
    m_hStopEvent        = NULL;
    m_hDataReady        = NULL;
    //
    m_captureThread     = NULL;

    m_hWave             = NULL;
    m_waveHeaders       = NULL;
    m_outputBufferNum   = 0;
    m_outputBufferIndex = 0;

    m_streamData        = init_Buffer();

    if (m_pMediaObj!=NULL) m_pMediaObj->AddRef();

    InitializeCriticalSection(&m_lock);
}



CWinAudioStream::~CWinAudioStream()
{
    DEBUG_INFO("DESTRUCTOR: CWinAudioStream: START\n");
    //
    closeOutput();
    stopCapture();

    // 停止後なので，イベントを使用するスレッドは存在しない
    if (m_hStopEvent!=NULL) {
        CloseHandle(m_hStopEvent);
        m_hStopEvent = NULL;
    }
    if (m_hDataReady!=NULL) {
        CloseHandle(m_hDataReady);
        m_hDataReady = NULL;
    }
    free_Buffer(&m_streamData);

    // コンストラクタの AddRef() に対応
    if (m_pMediaObj!=NULL) {
        m_pMediaObj->Release();
        m_pMediaObj = NULL;
    }

    DeleteCriticalSection(&m_lock);

    DEBUG_INFO("DESTRUCTOR: CWinAudioStream: END\n");
}



/**
BOOL  CWinAudioStream::startCapture(WAVEFORMATEX* fmt)

キャプチャを開始する．fmt が NULL の場合はメディアオブジェクトの現在の出力形式を使用する．
キャプチャにはメディアオブジェクトが必要なので，fmt を指定してもメディアオブジェクトが NULL なら失敗する．

@retval FALSE  メディアオブジェクトが無い，既にキャプチャ中，形式が不正，資源の確保やスレッドの起動に失敗した．
*/
BOOL  CWinAudioStream::startCapture(WAVEFORMATEX* fmt)
{
    if (m_pMediaObj==NULL) return FALSE;
    if (m_captureThread!=NULL) return FALSE;            // 二重開始の拒否

    // フォーマット
    WAVEFORMATEX* format = NULL;
    if (fmt!=NULL) format = _dup_waveformat(fmt, (size_t)-1);
    else           format = _get_media_waveformat(m_pMediaObj);
    if (format==NULL) return FALSE;

    unsigned __int64 bufsz = (unsigned __int64)format->nSamplesPerSec*format->nBlockAlign;     // 1秒分
    ::free(format);
    if (bufsz==0 || bufsz>(unsigned __int64)(INT_MAX-1)) return FALSE;

    // イベント（破棄時まで保持する）
    if (m_hStopEvent==NULL) m_hStopEvent = CreateEvent(NULL, TRUE,  FALSE, NULL);   // 手動リセット
    if (m_hDataReady==NULL) m_hDataReady = CreateEvent(NULL, FALSE, FALSE, NULL);   // 自動リセット
    if (m_hStopEvent==NULL || m_hDataReady==NULL) return FALSE;
    ResetEvent(m_hStopEvent);
    ResetEvent(m_hDataReady);

    m_readBufferSize  = (ULONG)bufsz;
    m_readBufferCount = 0;
    m_readBufferIndex = 0;
    m_readBuffer      = NULL;
    m_writeBuffer     = NULL;

    // make Stack
    BOOL ok = TRUE;
    EnterCriticalSection(&m_lock);
    for (UINT i=0; i<MaxReadBuffers; i++) {
        CWinMediaBuffer* pMediaBuf = new CWinMediaBuffer(m_readBufferSize);
        if (pMediaBuf->getBuffer()==NULL || pMediaBuf->getBuffer()->buf==NULL) {
            delete pMediaBuf;
            ok = FALSE;
            break;
        }
        m_bufferStack.push(pMediaBuf);
    }
    LeaveCriticalSection(&m_lock);

    // 読み出し用（stopCapture() では解放しない．再開始時と破棄時に解放する）
    free_Buffer(&m_streamData);
    if (ok) {
        m_streamData = make_Buffer((int)m_readBufferSize);
        if (m_streamData.buf==NULL) ok = FALSE;
    }

    // スレッドの起動
    if (ok) {
        m_captureThread = AfxBeginThread(CaptureThread, (LPVOID)this, THREAD_PRIORITY_NORMAL, 0, CREATE_SUSPENDED);
        if (m_captureThread==NULL) ok = FALSE;
    }
    if (!ok) {
        SetEvent(m_hStopEvent);
        stopCapture();
        return FALSE;
    }

    m_captureThread->m_bAutoDelete = FALSE;             // 終了後も CWinThread を保持し，stopCapture() で delete する
    m_captureThread->ResumeThread();
    ::Sleep(10);

    return TRUE;
}



/**
void  CWinAudioStream::stopCapture(void)

キャプチャを停止し，スレッドの終了を待ってからバッファを解放する．
読み出し中の Read() は停止イベントにより待機から解放される．イベントのハンドルは破棄時までクローズしない．
スレッドの終了を確認できなかった場合は，スレッドが使用中の可能性があるバッファを解放しない．
*/
void  CWinAudioStream::stopCapture(void)
{
    if (m_hStopEvent!=NULL) SetEvent(m_hStopEvent);    // 手動リセットなので通知を取りこぼさない
    if (m_hDataReady!=NULL) SetEvent(m_hDataReady);

    BOOL thread_done = TRUE;
    if (m_captureThread!=NULL) {
        // スレッドが終了するまで待つ
        DWORD ret = WaitForSingleObject(m_captureThread->m_hThread, INFINITE);
        if (ret==WAIT_OBJECT_0) {
            delete m_captureThread;                     // m_hThread は CWinThread のデストラクタがクローズする
            m_captureThread = NULL;
        }
        else {
            DEBUG_ERROR("CWinAudioStream::stopCapture(): ERROR: failed to wait for capture thread!!\n");
            thread_done = FALSE;
        }
    }
    if (!thread_done) return;                           // 使用中の可能性がある資源は解放しない

    //
    EnterCriticalSection(&m_lock);

    Back2BufferStackAll();

    // 書き込み途中のバッファ（スタックにもキューにも無い）を回収する
    if (m_writeBuffer!=NULL) {
        Back2BufferStack(m_writeBuffer);
        m_writeBuffer = NULL;
    }

    // delete Stack
    while(!m_bufferStack.empty()) {
        CWinMediaBuffer* pMediaBuf = m_bufferStack.top();
        m_bufferStack.pop();
        delete pMediaBuf;
    }

    LeaveCriticalSection(&m_lock);

    return;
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



Buffer  CWinAudioStream::input(void)
{
    if (m_streamData.buf!=NULL) {
        ULONG len = 0;
        Read((void*)m_streamData.buf, (ULONG)m_streamData.bufsz, &len);
        m_streamData.vldsz = (int)len;
    }
    return m_streamData;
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
*/
STDMETHODIMP  CWinAudioStream::Read(void* pData, ULONG cbBuffer, ULONG *pcbRead)
{
    if (pcbRead==NULL) return E_INVALIDARG;
    *pcbRead = 0;
    if (pData==NULL && cbBuffer>0) return E_INVALIDARG;

    ULONG bytesPendingToRead = cbBuffer;                // バッファの残り

    while (bytesPendingToRead>0 && IsCapturing()) {
        ReadOneBuffer((BYTE**)&pData, &bytesPendingToRead);
        if (bytesPendingToRead>0 && m_readBuffer==NULL) {
            // データの到着か停止のどちらかを待つ
            HANDLE handles[2] = { m_hDataReady, m_hStopEvent };
            DWORD  ret = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (ret!=WAIT_OBJECT_0 && ret!=WAIT_OBJECT_0+1) break;
        }
    }

    ULONG bytesRead = cbBuffer - bytesPendingToRead;    // 読み込んだデータ長
    m_readBufferCount += bytesRead;

    *pcbRead = bytesRead;

    return S_OK;
}



STDMETHODIMP  CWinAudioStream::Seek(LARGE_INTEGER dlibMove, DWORD dwOrigin, ULARGE_INTEGER *plibNewPosition )
{
    if (plibNewPosition!=NULL) plibNewPosition->QuadPart = m_readBufferCount + dlibMove.QuadPart;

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




////////////////////////////////////////////////////////////////////////////////////
// Private CWinAudioStream methods

CWinMediaBuffer*  CWinAudioStream::GetWriteBuffer()
{
    CWinMediaBuffer* pMediaBuf = NULL;

    EnterCriticalSection(&m_lock);

    if (m_bufferStack.size()>0) {
        pMediaBuf = m_bufferStack.top();
        m_bufferStack.pop();
        pMediaBuf->SetLength(0);
    }
    else if (m_bufferQueue.size()>0) {
        pMediaBuf = m_bufferQueue.front();
        m_bufferQueue.pop();
        pMediaBuf->SetLength(0);
    }

    LeaveCriticalSection(&m_lock);

    return pMediaBuf;
}



void  CWinAudioStream::Back2BufferStack(CWinMediaBuffer* pMediaBuf)
{
    if (pMediaBuf!=NULL) {
        EnterCriticalSection(&m_lock);
        //
        pMediaBuf->SetLength(0);
        m_bufferStack.push(pMediaBuf);
        //
        LeaveCriticalSection(&m_lock);
    }
}



void  CWinAudioStream::Back2BufferStackAll()
{
    EnterCriticalSection(&m_lock);

    while (m_bufferQueue.size()>0) {
        CWinMediaBuffer* pMediaBuf = m_bufferQueue.front();
        m_bufferQueue.pop();
        Back2BufferStack(pMediaBuf);
    }

    if (m_readBuffer!=NULL) Back2BufferStack(m_readBuffer);

    m_readBufferIndex = 0;
    m_readBuffer = NULL;
    //
    LeaveCriticalSection(&m_lock);
}



/**
キャプチャしたデータを書き込み用バッファに追記する．バッファが一杯になったらキューに入れ，次のバッファに続きを書く．
空きバッファが無い場合は，GetWriteBuffer() の規則（最も古い未読バッファの再利用）に従う．
*/
void  CWinAudioStream::QueueCapturedData(BYTE* pData, UINT cbData)
{
    if (pData==NULL || cbData==0) return;

    while (cbData>0) {
        if (m_writeBuffer==NULL) m_writeBuffer = GetWriteBuffer();
        if (m_writeBuffer==NULL) return;                // 空きバッファが無い．残りは破棄する

        BYTE* pWriteData  = NULL;
        DWORD cbWriteData = 0;
        DWORD cbMaxLength = 0;

        m_writeBuffer->GetBufferAndLength(&pWriteData, &cbWriteData);
        m_writeBuffer->GetMaxLength(&cbMaxLength);
        if (pWriteData==NULL || cbMaxLength==0) return;
        if (cbWriteData>cbMaxLength) cbWriteData = cbMaxLength;

        DWORD space = cbMaxLength - cbWriteData;         // 加算によるオーバーフローを避ける
        if (space==0) {
            QueueCapturedBuffer(m_writeBuffer);
            m_writeBuffer = NULL;
            continue;
        }

        DWORD cbCopy = (cbData<space) ? cbData : space;
        memcpy(pWriteData + cbWriteData, pData, cbCopy);
        m_writeBuffer->SetLength(cbWriteData + cbCopy);
        pData  += cbCopy;
        cbData -= cbCopy;

        if (cbWriteData + cbCopy==cbMaxLength) {
            QueueCapturedBuffer(m_writeBuffer);
            m_writeBuffer = NULL;
        }
    }
}



void  CWinAudioStream::QueueCapturedBuffer(CWinMediaBuffer* pMediaBuf)
{
    EnterCriticalSection(&m_lock);

    m_bufferQueue.push(pMediaBuf);
    SetEvent(m_hDataReady);

    LeaveCriticalSection(&m_lock);
}



void  CWinAudioStream::ReadOneBuffer(BYTE** ppbData, ULONG* pcbData)
{
    EnterCriticalSection(&m_lock);

    //
    if (m_readBuffer==NULL) {
        if(m_bufferQueue.size()!=0) {
            m_readBuffer = m_bufferQueue.front();
            m_bufferQueue.pop();
        }
    }

    //
    if (m_readBuffer!=NULL) {
        //Copy as much data as we can or need
        BYTE* pData = NULL;
        DWORD dwDataLength = 0;
        m_readBuffer->GetBufferAndLength(&pData, &dwDataLength);

        ULONG cbToCopy = 0;
        if (dwDataLength>m_readBufferIndex) cbToCopy = min(dwDataLength-m_readBufferIndex, *pcbData);
        if (cbToCopy>0) memcpy(*ppbData, pData+m_readBufferIndex, cbToCopy);
        *ppbData = (*ppbData) + cbToCopy;
        *pcbData = (*pcbData) - cbToCopy;
        m_readBufferIndex    += cbToCopy;

        //
        if (m_readBufferIndex>=dwDataLength) {
            Back2BufferStack(m_readBuffer);
            m_readBuffer = NULL;
            m_readBufferIndex = 0;

            if (m_bufferQueue.size()!=0) {
                m_readBuffer = m_bufferQueue.front();
                m_bufferQueue.pop();
            }
        }
    }

    LeaveCriticalSection(&m_lock);
}



UINT   CWinAudioStream::CaptureThread(LPVOID pParam)
{
    CWinAudioStream* pthis = (CWinAudioStream*)pParam;
    return pthis->CaptureThread();
}



UINT  CWinAudioStream::CaptureThread(void)
{
    HANDLE mmHandle = NULL;
    DWORD  mmTaskIndex = 0;

    HRESULT hr = S_OK;
    bool bContinue = true;

    BYTE* pbOutputBuffer = NULL;
    CWinMediaBuffer outputBuffer(m_readBufferSize);

    DMO_OUTPUT_DATA_BUFFER OutputBufferStruct = {0};
    OutputBufferStruct.pBuffer = (IMediaBuffer*)&outputBuffer;

    DWORD dwStatus   = 0;
    ULONG cbProduced = 0;

    //
    mmHandle = AvSetMmThreadCharacteristics(_T("Audio"), &mmTaskIndex);

    while(bContinue) {
        //
        if (WaitForSingleObject(m_hStopEvent, 0)==WAIT_OBJECT_0) {
            bContinue = false;
            continue;
        }

        do {
            outputBuffer.clear();
            OutputBufferStruct.dwStatus = 0;

            hr = m_pMediaObj->ProcessOutput(0, 1, &OutputBufferStruct, &dwStatus);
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
            if (cbProduced>0) {
                QueueCapturedData(pbOutputBuffer, cbProduced);
                //Write(pbOutputBuffer, cbProduced, NULL);  // for TEST
            }

        } while (OutputBufferStruct.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE);

        //
        Sleep(10);
    }

    // 異常終了の場合も停止状態にして，Read() で待機しているスレッドを解放する
    SetEvent(m_hStopEvent);
    SetEvent(m_hDataReady);
    if (mmHandle!=NULL) AvRevertMmThreadCharacteristics(mmHandle);

    //
    if (FAILED(hr)) return FALSE;
    return TRUE;
}

