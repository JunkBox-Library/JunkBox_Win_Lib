#pragma once

#ifndef _WIN32_WINNT
#define _WIN32_WINNT _WIN32_WINNT_MAXVER
#endif


#include  <afxmt.h>
#include  "buffer.h"

#define  JBXWL_DEFAULT_SMNAME  "JBXWL_WinSharedMemory"
#define  JBXWL_DEFAULT_SMSIZE  4096


//
namespace jbxwl {


/**
class CWinSharedMem

名前付き共有メモリ（データ用とサイズ用の 2つのマッピング）と名前付きミューテックスによるプロセス間のデータ受け渡し．

- put() は buf の内容を共有データの末尾に追記する．容量不足や共有された長さが異常な場合は一切書き込まない．
- get() は共有データ全体を buf に取得し，取得に成功した場合に限り共有された長さを 0 にする．
- データを書き込んでから長さを更新するので，書き込み途中でプロセスが終了しても長さとデータの整合性は保たれる．
*/
class CWinSharedMem
{
public:
    CWinSharedMem(void);
    CWinSharedMem(const char* name, int size = JBXWL_DEFAULT_SMSIZE);
    virtual ~CWinSharedMem(void);

protected:
    HANDLE  m_hMapping        = NULL;     // メモリマップドファイルのハンドル
    HANDLE  m_hMapping_sz     = NULL;     // サイズ用メモリマップドファイルのハンドル
    void*   m_pMappingView    = NULL;     // ファイルのビューへのポインタ
    void*   m_pMappingView_sz = NULL;     // サイズ用ファイルのビューへのポインタ
    CMutex* m_pMutex          = NULL;     // ミューテックスオブジェクト
    int     m_size            = 0;        // このインスタンスが要求したデータ容量（put() の上限）
    SIZE_T  m_view_size       = 0;        // 実際にマップされたデータ領域のサイズ（セクション全体．ページ単位）

    int     lock(void);                   // 1: 取得, 2: 放棄されたミューテックスを取得, 0: 失敗

public:
    int     get();
    void    put();
    Buffer* buf = NULL;
};



/// <summary>
/// ////////////////////////////////////////////////////////////
/// 
/// </summary>
extern CWinSharedMem* _Debug_SHM;

void  open_shm_debuger(void);
void  close_shm_debuger(void);




}       // namespace
