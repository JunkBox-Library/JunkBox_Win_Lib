
#include "WinSMTool.h"
#include "WinTools.h"


using namespace jbxwl;


// 管理情報の各項目のオフセット（バイト）
#define  _SM_OFF_MAGIC      0
#define  _SM_OFF_VERSION    4
#define  _SM_OFF_HDSIZE     8
#define  _SM_OFF_CAPACITY  12
#define  _SM_OFF_LENGTH    16
#define  _SM_OFF_STATE     20

#define  _SM_STATE_WRITING  0x00000001


// 固定位置の 32bit 整数の読み書き（アラインされた 4バイト単位で読み書きする）
static inline DWORD  _sm_get(void* view, int off)
{
    return *(volatile DWORD*)((unsigned char*)view + off);
}


static inline void  _sm_set(void* view, int off, DWORD val)
{
    *(volatile DWORD*)((unsigned char*)view + off) = val;
}



/**
CWinSharedMem::CWinSharedMem(void)

既定の名前（JBXWL_DEFAULT_SMNAME）と容量（JBXWL_DEFAULT_SMSIZE）で共有メモリを開く．
*/
CWinSharedMem::CWinSharedMem(void) : CWinSharedMem(JBXWL_DEFAULT_SMNAME, JBXWL_DEFAULT_SMSIZE)
{
}


/**
CWinSharedMem::CWinSharedMem(const char* name, int size)

名前 name の共有メモリを論理容量 size で開く．無ければ作成して管理情報を初期化する．

既存の共有メモリの管理情報が，形式（magic/version/header_size）または論理容量 size と一致しない場合，
未初期化の場合，あるいは実際にマップされた領域が足りない場合は接続を拒否する．既存のデータと管理情報は変更しない．
size が JBXWL_SM_MAX_SIZE を超える場合も初期化に失敗する．

初期化に失敗した場合，get() は -1 を返し，put() は何もしない．破棄は常に安全に行える．
*/
CWinSharedMem::CWinSharedMem(const char* name, int size)
{
    if (name==NULL) name = JBXWL_DEFAULT_SMNAME;
    if (size<=0) size = JBXWL_DEFAULT_SMSIZE;
    if (size>JBXWL_SM_MAX_SIZE) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: too large size (%d)!!\n", size);
        buf = new_Buffer(JBXWL_DEFAULT_SMSIZE);     // 初期化失敗時も buf は使えるようにしておく（従来どおり）
        return;
    }

    buf = new_Buffer(size);
    if (buf==NULL || buf->buf==NULL) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: memory allocation error!!\n");
        del_Buffer(&buf);
        return;
    }

    CString smname = mbs2ts((char*)name) + _T(JBXWL_SM_NAME_SUFFIX);
    CString mxname = mbs2ts((char*)name) + _T(JBXWL_SM_MUTEX_SUFFIX);

    // ミューテックス（初期化と検証もこのミューテックスで保護する）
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
        release();
        return;
    }

    int lk = lock();
    if (lk==0) {
        DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: failed to lock mutex!!\n");
        release();
        return;
    }

    BOOL ok = FALSE;
    do {
        // 新規作成か既存への接続かを区別する（既存なら現在のサイズのセクションが返る）
        DWORD mapsz = (DWORD)(JBXWL_SM_HEADER_SIZE + size);
        ::SetLastError(ERROR_SUCCESS);
        m_hMapping = ::CreateFileMapping(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, mapsz, (LPCTSTR)smname);
        DWORD lasterr = ::GetLastError();
        if (m_hMapping==NULL) {
            DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: mapping error!!\n");
            break;
        }
        BOOL existed = (lasterr==ERROR_ALREADY_EXISTS);

        m_pMappingView = ::MapViewOfFile(m_hMapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);    // セクション全体
        if (m_pMappingView==NULL) {
            DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: view error!!\n");
            break;
        }

        // 物理的に参照可能な範囲（ページ単位）．論理容量の判定には使わない
        MEMORY_BASIC_INFORMATION mbi;
        if (::VirtualQuery(m_pMappingView, &mbi, sizeof(mbi))==0) break;
        m_view_size = mbi.RegionSize;
        if (m_view_size<(SIZE_T)JBXWL_SM_HEADER_SIZE) {
            DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: existing shared memory is too small!!\n");
            break;
        }

        if (!existed) {
            if (m_view_size<(SIZE_T)mapsz) break;
            // 新規作成: 管理情報を初期化する（magic は最後に書く）
            _sm_set(m_pMappingView, _SM_OFF_VERSION,  JBXWL_SM_VERSION);
            _sm_set(m_pMappingView, _SM_OFF_HDSIZE,   JBXWL_SM_HEADER_SIZE);
            _sm_set(m_pMappingView, _SM_OFF_CAPACITY, (DWORD)size);
            _sm_set(m_pMappingView, _SM_OFF_LENGTH,   0);
            _sm_set(m_pMappingView, _SM_OFF_STATE,    0);
            _sm_set(m_pMappingView, 24, 0);
            _sm_set(m_pMappingView, 28, 0);
            ::MemoryBarrier();
            _sm_set(m_pMappingView, _SM_OFF_MAGIC,    JBXWL_SM_MAGIC);
        }
        else {
            // 既存: 管理情報を検証するだけで変更しない
            if (_sm_get(m_pMappingView, _SM_OFF_MAGIC)!=JBXWL_SM_MAGIC) {
                DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: existing shared memory is not initialized or has another format!!\n");
                break;
            }
            if (_sm_get(m_pMappingView, _SM_OFF_VERSION)!=JBXWL_SM_VERSION || _sm_get(m_pMappingView, _SM_OFF_HDSIZE)!=JBXWL_SM_HEADER_SIZE) {
                DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: version of existing shared memory is different!!\n");
                break;
            }
            DWORD cap = _sm_get(m_pMappingView, _SM_OFF_CAPACITY);
            if (cap!=(DWORD)size) {
                DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: capacity mismatch (existing %u, requested %d)!!\n", cap, size);
                break;
            }
            if (m_view_size<(SIZE_T)mapsz) {
                DEBUG_ERROR("CWinSharedMem::CWinSharedMem(): ERROR: mapped region is smaller than capacity!!\n");
                break;
            }
        }
        m_size = size;
        ok = TRUE;
    } while (0);

    m_pMutex->Unlock();
    if (!ok) release();
}


CWinSharedMem::~CWinSharedMem(void)
{
    release();
    del_Buffer(&buf);
}


/**
void  CWinSharedMem::release(void)

このインスタンスの共有資源（ビュー，ハンドル，ミューテックス）を解放する．共有データには触れない．
buf は初期化に失敗した後も呼び出し側が使えるように残す（デストラクタで解放する）．
*/
void  CWinSharedMem::release(void)
{
    if (m_pMappingView!=NULL) ::UnmapViewOfFile(m_pMappingView);
    if (m_hMapping!=NULL)     ::CloseHandle(m_hMapping);
    if (m_pMutex!=NULL) delete m_pMutex;

    m_pMappingView = NULL;
    m_hMapping     = NULL;
    m_pMutex       = NULL;
    m_size         = 0;
    m_view_size    = 0;
}


/**
int  CWinSharedMem::lock(void)

ミューテックスを取得する．

@retval 1  取得した．
@retval 2  放棄された（所有していたプロセスが解放せずに終了した）ミューテックスを取得した．
           呼び出し側は check_header(TRUE) で管理情報を検証する．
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
int  CWinSharedMem::check_header(BOOL abandoned)

ロックを取得した状態で管理情報を検証する．length の範囲は検証しない（get()/put() で扱う）．

abandoned が TRUE（放棄されたミューテックスを取得した）で書き込み中の印がある場合は，
確定済みの length より後ろの書き込み途中のデータを捨てたものとして印を消す．

@retval 0   正常．
@retval -5  形式または論理容量が接続時と異なる（何も変更していない）．
*/
int  CWinSharedMem::check_header(BOOL abandoned)
{
    if (_sm_get(m_pMappingView, _SM_OFF_MAGIC)!=JBXWL_SM_MAGIC ||
        _sm_get(m_pMappingView, _SM_OFF_VERSION)!=JBXWL_SM_VERSION ||
        _sm_get(m_pMappingView, _SM_OFF_HDSIZE)!=JBXWL_SM_HEADER_SIZE ||
        _sm_get(m_pMappingView, _SM_OFF_CAPACITY)!=(DWORD)m_size) {
        DEBUG_ERROR("CWinSharedMem::check_header(): ERROR: management information is broken!!\n");
        return -5;
    }

    DWORD state = _sm_get(m_pMappingView, _SM_OFF_STATE);
    if (state & _SM_STATE_WRITING) {
        if (abandoned) {
            DEBUG_WARN("CWinSharedMem::check_header(): WARNING: writing was interrupted. uncommitted data is discarded.\n");
        }
        _sm_set(m_pMappingView, _SM_OFF_STATE, state & ~_SM_STATE_WRITING);
    }
    return 0;
}


/**
int  CWinSharedMem::get()

確定済みの共有データを buf に取得し，取得に成功した場合に限り length を 0 にする．

@retval 0以上  取得したバイト数（0 はデータなし）．
@retval -1     未初期化（接続を拒否された場合を含む）．
@retval -2     ロックの取得に失敗した．共有データには触れていない．
@retval -3     length が破損していた（負，または論理容量より大きい）．管理情報の形式と容量は正常なので，
               どの参加プロセスもその範囲には書き込めず，正常なデータではない．length を 0 に戻した．
@retval -4     buf へのコピー（領域の確保）に失敗した．共有データと length は保持している．
@retval -5     管理情報（形式または論理容量）が接続時と異なる．何も読み書きしていない．

@attention v1.5.3 までは常に共有された長さ（0以上）を返していた．負の戻り値は v1.5.3 より後の版で追加した．
*/
int  CWinSharedMem::get()
{
    if (m_pMappingView==NULL || m_pMutex==NULL || buf==NULL || m_size<=0) return -1;
    int lk = lock();
    if (lk==0) return -2;

    int ret = check_header(lk==2);
    if (ret==0) {
        int sz = (int)_sm_get(m_pMappingView, _SM_OFF_LENGTH);
        if (sz<0 || sz>m_size) {
            DEBUG_WARN("CWinSharedMem::get(): WARNING: shared length is broken (%d). reset.\n", sz);
            _sm_set(m_pMappingView, _SM_OFF_LENGTH, 0);           // 破損からの復旧
            ret = -3;
        }
        else if (sz>0) {
            unsigned char* data = (unsigned char*)m_pMappingView + JBXWL_SM_HEADER_SIZE;
            if (copy_b2Buffer(data, buf, sz)==sz) {
                _sm_set(m_pMappingView, _SM_OFF_LENGTH, 0);       // コピーに成功した場合だけクリア
                ret = sz;
            }
            else {
                ret = -4;
            }
        }
    }

    m_pMutex->Unlock();
    return ret;
}


/**
void  CWinSharedMem::put()

buf の内容（vldsz バイト）を確定済みの共有データの末尾に追記する．

次の場合は何も書き込まず，共有データと管理情報を変更しない．
- 未初期化，buf が無効（NULL，vldsz<=0，vldsz>bufsz）
- ロックの取得に失敗した
- 管理情報（形式または論理容量）が接続時と異なる
- length が異常（負，または論理容量を超える）
- 空き容量が不足している（新しいデータの一部だけを書き込むことはしない）
*/
void  CWinSharedMem::put()
{
    if (m_pMappingView==NULL || m_pMutex==NULL || m_size<=0) return;
    if (buf==NULL || buf->buf==NULL || buf->vldsz<=0 || buf->vldsz>buf->bufsz) return;
    int lk = lock();
    if (lk==0) return;

    if (check_header(lk==2)==0) {
        int seeksz = (int)_sm_get(m_pMappingView, _SM_OFF_LENGTH);
        if (seeksz>=0 && seeksz<=m_size && buf->vldsz<=m_size-seeksz) {     // 加算は行わずに比較する
            unsigned char* data = (unsigned char*)m_pMappingView + JBXWL_SM_HEADER_SIZE;
            DWORD state = _sm_get(m_pMappingView, _SM_OFF_STATE);
            _sm_set(m_pMappingView, _SM_OFF_STATE, state | _SM_STATE_WRITING);
            ::MemoryBarrier();
            memcpy(data + seeksz, buf->buf, buf->vldsz);                        // データを先に書く
            ::MemoryBarrier();
            _sm_set(m_pMappingView, _SM_OFF_LENGTH, (DWORD)(seeksz + buf->vldsz));  // 書き込み完了後に長さを確定する
            ::MemoryBarrier();
            _sm_set(m_pMappingView, _SM_OFF_STATE, state & ~_SM_STATE_WRITING);
        }
        else {
            DEBUG_WARN("CWinSharedMem::put(): WARNING: no space or broken length (%d + %d > %d). discarded.\n", seeksz, buf->vldsz, m_size);
        }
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
