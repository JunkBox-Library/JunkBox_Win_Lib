#pragma once

#ifndef _WIN32_WINNT
#define _WIN32_WINNT _WIN32_WINNT_MAXVER
#endif


#include  <afxmt.h>
#include  "buffer.h"

#define  JBXWL_DEFAULT_SMNAME  "JBXWL_WinSharedMemory"
#define  JBXWL_DEFAULT_SMSIZE  4096

// 管理形式 (v2)．名前付きオブジェクトの名前に付ける接尾辞で旧形式（v1.5.3 まで）と分離する．
#define  JBXWL_SM_NAME_SUFFIX     "_JBXWL_SM_V2"
#define  JBXWL_SM_MUTEX_SUFFIX    "_JBXWL_SM_V2_mutex"
#define  JBXWL_SM_MAGIC           0x4D53584A      // "JXSM" (リトルエンディアン)
#define  JBXWL_SM_VERSION         2
#define  JBXWL_SM_HEADER_SIZE     32              // 管理情報のバイト数（固定）
#define  JBXWL_SM_MAX_SIZE        (0x7fffffff - JBXWL_SM_HEADER_SIZE - 1)   // 論理容量の上限 (バイト)


//
namespace jbxwl {


/**
class CWinSharedMem

名前付き共有メモリと名前付きミューテックスによるプロセス間のデータ受け渡し．

共有メモリの先頭 JBXWL_SM_HEADER_SIZE バイトは管理情報で，32bit 整数（リトルエンディアン）を固定位置に置く．
構造体のサイズやパディングには依存しないので，Win32 と x64 のプロセスで共有できる．
@code
    オフセット  0: magic       JBXWL_SM_MAGIC
                4: version     JBXWL_SM_VERSION
                8: header_size JBXWL_SM_HEADER_SIZE
               12: capacity    論理容量（バイト）．作成したプロセスが指定した値．ページの丸めに依存しない．
               16: length      確定済みの有効データ長（0〜capacity）
               20: state       bit0: 書き込み中
               24: reserved    0
               28: reserved    0
               32〜: データ（capacity バイト）
@endcode

- 初期化（新規作成と既存の管理情報の検証）は名前付きミューテックスで保護する．
  既存の共有メモリに接続する場合は管理情報を初期化しない．
- 形式（magic/version/header_size）が異なる，論理容量が要求と異なる，未初期化，
  または実際にマップされた領域が足りない場合は接続を拒否する（get() は -1，put() は何もしない）．既存のデータは変更しない．
- put() は buf の内容を確定済みデータの末尾に追記する．容量不足や管理情報が異常な場合は一切書き込まない．
  データを書き込んでから length を更新する（書き込み中は state に印を付ける）．
- get() は確定済みのデータ全体を buf に取得し，取得に成功した場合に限り length を 0 にする．
- 所有していたプロセスが解放せずに終了したミューテックス（WAIT_ABANDONED）を取得した場合は，管理情報を検証する．
  length はデータの書き込み完了後にだけ更新されるので，0〜length の確定済みデータは有効とみなし，
  length より後ろの書き込み途中のデータは捨てる（state の印を消す）．管理情報が不正なら何も読み書きせずにエラーにする．
  なお，get() のコピー後，length を 0 にする前に終了した場合は，同じデータが再度取得されることがある．

旧形式（データ用とサイズ用の 2つのマッピング）のプロセスとは名前が異なるので接続しない（データの交換もできない）．
*/
class CWinSharedMem
{
public:
    CWinSharedMem(void);
    CWinSharedMem(const char* name, int size = JBXWL_DEFAULT_SMSIZE);
    virtual ~CWinSharedMem(void);

protected:
    HANDLE  m_hMapping        = NULL;     // メモリマップドファイルのハンドル
    void*   m_pMappingView    = NULL;     // ビュー（管理情報 + データ）へのポインタ
    CMutex* m_pMutex          = NULL;     // ミューテックスオブジェクト
    int     m_size            = 0;        // 論理容量（バイト）．全ての参加プロセスで同じ値
    SIZE_T  m_view_size       = 0;        // 実際にマップされた領域のサイズ（物理的に参照可能な範囲．論理容量とは別）

    int     lock(void);                   // 1: 取得, 2: 放棄されたミューテックスを取得, 0: 失敗
    int     check_header(BOOL abandoned); // 0: 正常, 負: 管理情報の不整合
    void    release(void);                // 資源の解放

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
