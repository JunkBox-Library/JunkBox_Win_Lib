#pragma once

/**
@brief    オーディオストリーム ヘッダ  
@file     WinAudioStream.h
@version  0.9
@date     2013 1/7
@author   Fumi.Iseki

@attention
Original Sample is KinectAudioStream.h (Kinect Developer Toolkit)
*/

#include  "WinMediaBuffer.h"

#include  <mmreg.h>     // WAVEFORMATEX
#include  <avrt.h>      // MMCSS(AvSetMmThreadCharacteristics)
#include  <MMSystem.h>  // outout of Wave


// Lib
#pragma comment(lib, "avrt.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "Msdmo.lib")       // MoFreeMediaType
#pragma comment(lib, "amstrmid.lib")    // FORMAT_WaveFormatEx


//
namespace jbxwl {


struct WinAudioCaptureContext;        // キャプチャスレッドと読み出し側が共有する資源（WinAudioStream.cpp で定義）
struct WinAudioReadCounter;           // セッションごとの読み出しバイト数（WinAudioStream.cpp で定義）


/**
class CWinAudioStream

メディアオブジェクト (DMO) からのキャプチャと waveOut による出力を行うストリーム．

キャプチャスレッドと読み出し (Read) が使う資源（バッファ，イベント，メディアオブジェクトの参照）は
参照カウント付きのキャプチャコンテキストにまとめ，このオブジェクトとキャプチャスレッドがそれぞれ参照を持つ．
キャプチャスレッドはこのオブジェクト自体には触れない．キャプチャスレッドの CWinThread は自動削除とし，
このオブジェクトは終了の確認用に複製したスレッドハンドルだけを持つ．

startCapture() と stopCapture() は直列化される．stopCapture() はスレッドの終了を最大 10秒待つ
（10秒はスレッドの終了を待つ時間の上限であり，直列化のための待ちを含めた関数全体の上限ではない）．
終了を確認できない場合は停止要求中としてスレッドとコンテキストを保持し，終了を確認できるまで startCapture() を拒否する
（同じメディアオブジェクトを新旧のスレッドが同時に使わない）．
破棄時に終了を確認できない場合は，このオブジェクト側の参照とハンドルだけを手放す（スレッドを強制終了はしない）．
スレッドが後で終了すれば，コンテキストはスレッドが，CWinThread は MFC が解放する．
スレッドが永久に終了しない場合（DMO が戻らない場合）は，それらの資源は解放されない．

破棄と，他のスレッドからの Read()/Write() などの呼び出しを同時に行ってはならない（呼び出し側で同期すること）．
*/
class CWinAudioStream : public IStream
{
public:

    CWinAudioStream(IMediaObject *pObj);
    virtual ~CWinAudioStream(void);

    BOOL    startCapture(WAVEFORMATEX* format=NULL);
    void    stopCapture (void);
    Buffer  input(void);            // not free

    //
    BOOL    openOutput(ULONG bufcount=100, WAVEFORMATEX* format=NULL);
    void    closeOutput(void);
    void    output(Buffer buf);

private:
    //
    void    freeOutputHeaders(void);
    BOOL    IsCapturing(void);

public:
    /////////////////////////////////////////////
    // IUnknown methods
    //
    STDMETHODIMP_(ULONG) AddRef(void) { return InterlockedIncrement(&m_cRef);}

    STDMETHODIMP_(ULONG) Release(void)
    {
        UINT ref = InterlockedDecrement(&m_cRef);
        if (ref==0) delete this;
        return ref;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv)
    {
        if (riid==IID_IUnknown) {
            AddRef();
            *ppv = (IUnknown*)this;
            return S_OK;
        }
        else if (riid==IID_IStream) {
            AddRef();
            *ppv = (IStream*)this;
            return S_OK;
        }
        else return E_NOINTERFACE;
    }

    /////////////////////////////////////////////
    // IStream methods
    //
    STDMETHODIMP Read(void*, ULONG, ULONG*);
    STDMETHODIMP Seek(LARGE_INTEGER, DWORD, ULARGE_INTEGER*);
    STDMETHODIMP Write(const void*, ULONG, ULONG*);

    // Not Implement
    STDMETHODIMP SetSize(ULARGE_INTEGER) { return E_NOTIMPL;}
    STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) { return E_NOTIMPL;}
    STDMETHODIMP Commit(DWORD) { return E_NOTIMPL;}
    STDMETHODIMP Revert(void)  { return E_NOTIMPL;}
    STDMETHODIMP LockRegion  (ULARGE_INTEGER, ULARGE_INTEGER, DWORD) { return E_NOTIMPL;}
    STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) { return E_NOTIMPL;}
    STDMETHODIMP Stat(STATSTG*, DWORD) { return E_NOTIMPL;}
    STDMETHODIMP Clone(IStream**)      { return E_NOTIMPL;}

private:
    CRITICAL_SECTION    m_lock;         // m_ctx，m_hCaptureThread，m_state，m_lastCounter，m_streamData，m_inputActive の受け渡しを保護する
    CRITICAL_SECTION    m_ctrl;         // startCapture()/stopCapture() を直列化する（スレッドの終了待ちの間も保持する）

    UINT                m_cRef;         // Number of references
    IMediaObject*       m_pMediaObj;

private:    // Input
    WinAudioCaptureContext* m_ctx;      // キャプチャ中（または停止後スレッド終了待ち）のコンテキスト
    HANDLE              m_hCaptureThread;   // キャプチャスレッドの終了確認用（複製したハンドル．CWinThread は自動削除）
    WinAudioReadCounter* m_lastCounter; // 最後に終了したセッションの読み出しバイト数（停止後の Seek() 用）
    int                 m_state;        // IDLE / RUNNING / STOPPING（停止要求後，スレッドの終了未確認）
    LONG                m_inputActive;  // 実行中の input() の数

    WinAudioCaptureContext* acquireContext(void);   // m_ctx の参照を 1つ増やして返す
    BOOL    stopCaptureThread(void);    // stopCapture() の本体．スレッドの終了を確認できた（またはキャプチャしていない）場合 TRUE
    BOOL    reapThread(DWORD wait);     // 終了したスレッドを回収して IDLE にする（m_ctrl を取得して呼ぶ）

private:    // Output
    static const UINT   MaxOutputBuffers = 2*1024*1024; 

    HWAVEOUT            m_hWave;
    WAVEHDR*            m_waveHeaders;

    ULONG               m_outputBufferNum;
    ULONG               m_outputBufferIndex;

    Buffer              m_streamData;
};


}       // namespace


