
#include "WinSMTool.h"
#include "WinTools.h"


using namespace jbxwl;


/**
CWinSharedMem::CWinSharedMem(void)

既定の名前（JBXWL_DEFAULT_SMNAME）と容量（JBXWL_DEFAULT_SMSIZE）で共有メモリを開く．
*/
CWinSharedMem::CWinSharedMem(void) : CWinSharedMem(JBXWL_DEFAULT_SMNAME, JBXWL_DEFAULT_SMSIZE)
{
}


/**
CWinSharedMem::CWinSharedMem(const char* name, int size)

名前 name の共有メモリを開く（無ければ容量 size で作成する）．

データ用のビューはセクション全体をマップする．既存のセクションが size より大きい場合でも，
他のプロセスが書き込んだ正常なデータを全て参照できる．既存のセクションがページ単位で size より
小さい場合（容量不一致）は初期化に失敗する．

初期化に失敗した場合，get() は -1 を返し，put() は何もしない．破棄は常に安全に行える．
*/
CWinSharedMem::CWinSharedMem(const char* name, int size)
{
    if (name==NULL) name = JBXWL_DEFAULT_SMNAME;
    if (size<=0) size = JBXWL_DEFAULT_SMSIZE;
    m_size = size;

    buf = new_Buffer(size);
    if (buf==NULL || buf->buf==NULL) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: memory allocation error!!\n");
        return;
    }

    CString smname = mbs2ts((char*)name);
    CString szname = smname + _T("_SZ");
    CString mxname = smname + _T("_mutex");

    // データ用のメモリマップドファイル
    m_hMapping = ::OpenFileMapping(FILE_MAP_ALL_ACCESS, FALSE, (LPCTSTR)smname);
    if (m_hMapping==NULL) {
        m_hMapping = ::CreateFileMapping(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)size, (LPCTSTR)smname);
    }
    if (m_hMapping==NULL) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: data mapping error!!\n");
        return;
    }

    // セクション全体をマップする
    m_pMappingView = ::MapViewOfFile(m_hMapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (m_pMappingView==NULL) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: data view error!!\n");
        return;
    }

    // 実際にマップされたサイズ（セクションのサイズをページ単位に切り上げた値）．
    // どの参加プロセスもこの範囲の外には書き込めないので，共有された長さの正当性の上限になる．
    MEMORY_BASIC_INFORMATION mbi;
    if (::VirtualQuery(m_pMappingView, &mbi, sizeof(mbi))==0 || mbi.RegionSize<(SIZE_T)size) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: existing shared memory is smaller than requested size!!\n");
        ::UnmapViewOfFile(m_pMappingView);
        m_pMappingView = NULL;
        return;
    }
    m_view_size = mbi.RegionSize;

    // サイズ用のメモリマップドファイル (int 1個)
    m_hMapping_sz = ::OpenFileMapping(FILE_MAP_ALL_ACCESS, FALSE, (LPCTSTR)szname);
    if (m_hMapping_sz==NULL) {
        m_hMapping_sz = ::CreateFileMapping(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(int), (LPCTSTR)szname);
    }
    if (m_hMapping_sz==NULL) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: size mapping error!!\n");
        return;
    }
    m_pMappingView_sz = ::MapViewOfFile(m_hMapping_sz, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(int));
    if (m_pMappingView_sz==NULL) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: size view error!!\n");
        return;
    }

    // ミューテックス
    try {
        m_pMutex = new CMutex((BOOL)FALSE, (LPCTSTR)mxname);
    }
    catch (CException* e) {
        e->Delete();
        m_pMutex = NULL;
    }
    if (m_pMutex!=NULL && m_pMutex->m_hObject==NULL) {
        delete m_pMutex;
        m_pMutex = NULL;
    }
    if (m_pMutex==NULL) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: mutex creation error!!\n");
    }
}


CWinSharedMem::~CWinSharedMem(void)
{
    if (m_pMappingView!=NULL)    ::UnmapViewOfFile(m_pMappingView);
    if (m_hMapping!=NULL)        ::CloseHandle(m_hMapping);
    if (m_pMappingView_sz!=NULL) ::UnmapViewOfFile(m_pMappingView_sz);
    if (m_hMapping_sz!=NULL)     ::CloseHandle(m_hMapping_sz);
    if (m_pMutex!=NULL) delete m_pMutex;

    m_pMappingView    = NULL;
    m_hMapping        = NULL;
    m_pMappingView_sz = NULL;
    m_hMapping_sz     = NULL;
    m_pMutex          = NULL;

    del_Buffer(&buf);
}


/**
int  CWinSharedMem::lock(void)

ミューテックスを取得する．

@retval 1  取得した．
@retval 2  放棄された（所有していたプロセスが解放せずに終了した）ミューテックスを取得した．
           put() はデータを書き込んでから長さを更新するので，長さとデータの整合性は保たれている．
           呼び出し側は通常どおり長さの正当性を検査して処理を続ける．
@retval 0  取得に失敗した（ミューテックスを所有していない）．
*/
int  CWinSharedMem::lock(void)
{
    if (m_pMutex==NULL || m_pMutex->m_hObject==NULL) return 0;

    DWORD ret = ::WaitForSingleObject(m_pMutex->m_hObject, INFINITE);
    if (ret==WAIT_OBJECT_0) return 1;
    if (ret==WAIT_ABANDONED) {
        DEBUG_WARN("CWinSharedMem::lock(): WARNING: abandoned mutex was acquired.\n");
        return 2;
    }
    return 0;
}


/**
int  CWinSharedMem::get()

共有メモリの内容を buf に取得し，取得に成功した場合に限り共有された長さを 0 にする．

@retval 0以上  取得したバイト数（0 はデータなし）．
@retval -1     未初期化（バッファ，マッピング，ビュー，またはミューテックスの作成に失敗している）．
@retval -2     ロックの取得に失敗した．共有データには触れていない．
@retval -3     共有された長さが破損していた（負，または実際にマップされた領域より大きい）．
               どの参加プロセスもその範囲には書き込めないため正常なデータではない．長さを 0 に戻した．
@retval -4     buf へのコピー（領域の確保）に失敗した．共有データと長さは保持している．

@attention v1.5.3 までは常に共有された長さ（0以上）を返していた．負の戻り値は v1.5.3 より後の版で追加した．
*/
int  CWinSharedMem::get()
{
    if (m_pMappingView==NULL || m_pMappingView_sz==NULL || m_pMutex==NULL || buf==NULL) return -1;
    if (lock()==0) return -2;

    int ret  = 0;
    int sz   = 0;
    int zero = 0;
    memcpy(&sz, m_pMappingView_sz, sizeof(int));

    if (sz<0 || (SIZE_T)sz>m_view_size) {
        DEBUG_WARN("CWinSharedMem::get(): WARNING: shared length is broken (%d). reset.\n", sz);
        memcpy(m_pMappingView_sz, &zero, sizeof(int));          // 破損からの復旧
        ret = -3;
    }
    else if (sz>0) {
        if (copy_b2Buffer(m_pMappingView, buf, sz)==sz) {
            memcpy(m_pMappingView_sz, &zero, sizeof(int));      // コピーに成功した場合だけクリア
            ret = sz;
        }
        else {
            ret = -4;
        }
    }

    m_pMutex->Unlock();
    return ret;
}


/**
void  CWinSharedMem::put()

buf の内容（vldsz バイト）を共有データの末尾に追記する．

次の場合は何も書き込まず，共有データと長さを変更しない．
- 未初期化，buf が無効（NULL，vldsz<=0，vldsz>bufsz）
- ロックの取得に失敗した
- 共有された長さが異常（負，または容量 m_size を超える）
- 空き容量が不足している（新しいデータの一部だけを書き込むことはしない）
*/
void  CWinSharedMem::put()
{
    if (m_pMappingView==NULL || m_pMappingView_sz==NULL || m_pMutex==NULL) return;
    if (buf==NULL || buf->buf==NULL || buf->vldsz<=0 || buf->vldsz>buf->bufsz) return;
    if (lock()==0) return;

    int seeksz = 0;
    memcpy(&seeksz, m_pMappingView_sz, sizeof(int));

    if (seeksz>=0 && seeksz<=m_size && buf->vldsz<=m_size-seeksz) {
        memcpy((unsigned char*)m_pMappingView + seeksz, buf->buf, buf->vldsz);   // データを先に書く
        seeksz += buf->vldsz;
        memcpy(m_pMappingView_sz, &seeksz, sizeof(int));                       // 長さは最後に更新する
    }
    else {
        DEBUG_WARN("CWinSharedMem::put(): WARNING: no space or broken length (%d + %d > %d). discarded.\n", seeksz, buf->vldsz, m_size);
    }

    m_pMutex->Unlock();
    return;
}



//////////////////////////////////////////////////////////////////////////////////

CWinSharedMem* jbxwl::_Debug_SHM = NULL;


void  jbxwl::open_shm_debuger(void)
{
    jbxwl::_Debug_SHM = new CWinSharedMem("jbxwl_SHM_DEBUGGER");
}


void  jbxwl::close_shm_debuger(void)
{
    if (jbxwl::_Debug_SHM != NULL) delete(jbxwl::_Debug_SHM);
    jbxwl::_Debug_SHM = NULL;
}
