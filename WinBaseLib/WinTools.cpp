/**
  Windows用 Tool

*/

//
#include  "..\stdafx.h"

#include  "WinTools.h"


using namespace jbxl;
using namespace jbxwl;


////////////////////////////////////////////////////////////////////////////////////////
// Uicode

/////////////////////////////////////////////////////////////////
// 変換
//      locale が正しくないと，日本語の変換は失敗する．
//

Buffer  jbxwl::String2Buffer(CString str)
{
    Buffer buf = make_Buffer(CStringA(str).GetLength());

    copy_b2Buffer(CStringA(str).GetBuffer(), &buf, CStringA(str).GetLength());
    return buf;
}



Buffer  jbxwl::tc2Buffer(TCHAR* tchar, int size)
{
    if (size<0) size = LDATA;
    Buffer buf = make_Buffer(size);

#ifdef _UNICODE
    //setlocale(LC_ALL, ".UTF8");

    size_t len;
    int err = wcstombs_s(&len, (char*)buf.buf, buf.bufsz, tchar, _TRUNCATE);

    if (err!=0) clear_Buffer(&buf);
    else buf.vldsz = (int)Min(len-1, strlen((char*)buf.buf));
    buf.state = err;
#else
    copy_s2Buffer(tchar, &buf);
#endif

    return buf;
}


Buffer  jbxwl::ts2Buffer(LPCTSTR str, int size)
{
    if (size<0) size = (int)tcslen(str);

#ifdef _UNICODE
    //setlocale(LC_ALL, ".UTF8");

    Buffer buf = make_Buffer((size+1)*4);
    size_t len;

    int err = wcstombs_s(&len, (char*)buf.buf, buf.bufsz, str, _TRUNCATE);
    if (err!=0) clear_Buffer(&buf);
    else buf.vldsz = (int)Min(len-1, strlen((char*)buf.buf));
    buf.state = err;
#else
    Buffer buf = make_Buffer(size);
    copy_b2Buffer((char*)str, &buf, size);
#endif

    return buf;
}


/**
CString  jbxwl::mbs2ts(char* str)

マルチバイト文字列（CRT の現在のロケール）を CString に変換する．

変換結果は CString 自身のバッファに直接書き込む（スタック上に大きな一時バッファを置かない）．
変換後の文字数（終端を除く）は元のバイト数以下なので，(バイト数 + 1) 文字の領域で足りる．

@param  str  変換するマルチバイト文字列．
@retval 変換された文字列．str が NULL，空，長すぎる（INT_MAX 以上），または変換に失敗した場合は空文字列．
*/
CString  jbxwl::mbs2ts(char* str)
{
    CString buf = _T("");
    if (str==NULL) return buf;

#ifdef _UNICODE
    //setlocale(LC_ALL, ".UTF8");
    size_t size = strlen(str);
    if (size==0 || size>=(size_t)INT_MAX) return buf;

    size_t  len = 0;
    LPTSTR  ptchar = buf.GetBuffer((int)size + 1);              // 終端を含む文字数
    errno_t err = mbstowcs_s(&len, ptchar, size + 1, str, size); // 第3引数は文字数
    if (err!=0) ptchar[0] = _T('\0');
    buf.ReleaseBuffer(err==0 ? -1 : 0);
#else
    buf = (LPTSTR)str;
#endif

    return buf;
}


//
// 要 free.  NULL は絶対に返ってこない
// 
/*
inline char*  ts2mbs(LPCTSTR str)
{
    Buffer buf = ts2Buffer(str);
    return (char*)buf.buf;
}
*/


/**
int  jbxwl::copy_ts2Buffer(LPCTSTR str, Buffer* buf)

@retval 0以上  dstのバッファにコピーされた文字数．
@retval  -1    srcまたは dstが NULL
@retval  -2    メモリの確保に失敗した．何も実行されなかった．
*/
int  jbxwl::copy_ts2Buffer(LPCTSTR str, Buffer* buf)
{
    if (buf==NULL) return -1;
    int cc = 0;

#ifdef _UNICODE
    char* mbstr = ts2mbs(str);
    copy_s2Buffer(mbstr, buf);
    ::free(mbstr);
    cc = buf->vldsz;
#else
    cc = copy_s2Buffer((char*)str, buf);
#endif

    return cc;
}


/**
int  jbxwl::cat_ts2Buffer(LPCTSTR str, Buffer* buf)

@retval 0以上  dstのバッファにコピーされた文字数．
@retval  -1    srcまたは dstが NULL 
@retval  -2    メモリの確保に失敗した．何も実行されなかった．
*/
int  jbxwl::cat_ts2Buffer(LPCTSTR str, Buffer* buf)
{
    if (buf==NULL) return -1;
    int cc = 0;

#ifdef _UNICODE
    char* mbstr = ts2mbs(str);
    cat_s2Buffer(mbstr, buf);
    ::free(mbstr);
    cc = buf->vldsz;
#else
    cc = cat_s2Buffer((char*)str, buf);
#endif

    return cc;
}




/////////////////////////////////////////////////////////////////
// UTF-8, s-Jis
//
// ここでの「SJIS」は Windows のコードページ 932 (CP932) を指す．スレッドやシステムの ANSI コードページ
// (CP_THREAD_ACP / CP_ACP) には依存しない．CP932 は厳密な規格上の Shift_JIS (JIS X 0208) と次の点で異なる．
//   - NEC 特殊文字，NEC 選定 IBM 拡張文字，IBM 拡張文字を含む（例: ①，㈱，髙）．
//   - 一部の記号の Unicode への対応が異なる（例: 0x815F は U+FF3C，0x8160 は U+FF5E，0x8161 は U+2225）．
// 不正なバイト列，および CP932 で表現できない文字は置換せずに変換全体を失敗とし，init_Buffer() を返す．
// （v1.5.3 までは CP_THREAD_ACP を使い，表現できない文字は '?' 等に置換していた）


#define  _JBXWL_CP_SJIS     932     // Windows の CP932


/*
static Buffer  _wide_to_codepage(const wchar_t* wstr, int wlen, UINT to_cp)

Unicode (UTF-16) の文字列 wstr（wlen 文字，NUL 終端は不要）を to_cp (CP_UTF8 または CP932) に変換する．
不正なサロゲート（UTF-8 の場合）や to_cp で表現できない文字（CP932 の場合）があれば失敗とする．

@retval 変換結果．buf は NUL 終端される．vldsz は終端 NUL を含まない有効バイト数．
@retval 失敗した場合は init_Buffer()．
*/
static Buffer  _wide_to_codepage(const wchar_t* wstr, int wlen, UINT to_cp)
{
    Buffer buf = init_Buffer();
    if (wstr==NULL || wlen<=0) return buf;

    DWORD flags = (to_cp==CP_UTF8) ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    BOOL  used  = FALSE;
    BOOL* pused = (to_cp==CP_UTF8) ? NULL : &used;  // CP_UTF8 では既定文字の引数は NULL でなければならない

    int len_dst = WideCharToMultiByte(to_cp, flags, wstr, wlen, NULL, 0, NULL, pused);
    if (len_dst<=0 || len_dst>=INT_MAX || used) return buf;

    buf = make_Buffer(len_dst);         // len_dst+1 バイトをゼロ初期化して確保する（終端領域）
    if (buf.buf==NULL) return init_Buffer();

    used = FALSE;
    int ret = WideCharToMultiByte(to_cp, flags, wstr, wlen, (LPSTR)buf.buf, len_dst, NULL, pused);
    if (ret!=len_dst || used) {
        free_Buffer(&buf);
        return init_Buffer();
    }
    buf.buf[len_dst] = '\0';
    buf.vldsz = len_dst;
    return buf;
}


/*
static Buffer  _convert_codepage(void* ptr, size_t len, UINT from_cp, UINT to_cp)

from_cp の文字列 ptr（len バイト，NUL 終端は不要）を Unicode 経由で to_cp に変換する．
from_cp として不正なバイト列 (MB_ERR_INVALID_CHARS) や to_cp で表現できない文字があれば失敗とする．

@retval 変換結果．buf は NUL 終端される．vldsz は終端 NUL を含まない有効バイト数．
@retval 入力が NULL/空/長すぎる場合，または変換・確保に失敗した場合は init_Buffer()．
*/
static Buffer  _convert_codepage(void* ptr, size_t len, UINT from_cp, UINT to_cp)
{
    Buffer buf = init_Buffer();
    if (ptr==NULL || len==0 || len>=(size_t)INT_MAX) return buf;

    // from_cp -> Unicode
    int len_unic = MultiByteToWideChar(from_cp, MB_ERR_INVALID_CHARS, (LPCCH)ptr, (int)len, NULL, 0);
    if (len_unic<=0) return buf;

    wchar_t* buf_unic = new (std::nothrow) wchar_t[len_unic];
    if (buf_unic==NULL) return buf;

    int ret = MultiByteToWideChar(from_cp, MB_ERR_INVALID_CHARS, (LPCCH)ptr, (int)len, buf_unic, len_unic);
    if (ret==len_unic) {
        buf = _wide_to_codepage(buf_unic, len_unic, to_cp);
    }

    delete[] buf_unic;
    return buf;
}


/**
Buffer  jbxwl::utf8_to_sjis_byStr(CString str)

文字列 str を CP932 に変換する．
- Unicode 構成: str の Unicode 文字列をそのまま CP932 に変換する．
- MBCS 構成: str のバイト列を UTF-8 として解釈し，CP932 に変換する（関数名どおり）．

@attention v1.5.3 までは Unicode 構成でも一度 ACP の CStringA に変換してから UTF-8 として解釈していた．
@retval 変換結果（vldsz は終端 NUL を含まない）．空，不正な入力，表現できない文字の場合は init_Buffer()．
*/
Buffer  jbxwl::utf8_to_sjis_byStr(CString str)
{
    if (str.IsEmpty()) return init_Buffer();

#ifdef _UNICODE
    return _wide_to_codepage((LPCWSTR)str, str.GetLength(), _JBXWL_CP_SJIS);
#else
    return utf8_to_sjis((void*)(LPCSTR)str, (size_t)str.GetLength());
#endif
}


/**
Buffer  jbxwl::utf8_to_sjis(void* ptr, size_t len)

UTF-8 の文字列 ptr（len バイト）を CP932 に変換する．

@attention v1.5.3 より後の版では vldsz は終端 NUL を含まない有効バイト数（以前は終端を含む値，ただし実質不定）．
@attention v1.5.3 より後の版ではロケールに依存せず CP932 に変換し，不正な UTF-8 や CP932 で表現できない文字は失敗とする．
@retval 変換結果．失敗時は init_Buffer()（buf==NULL）．
*/
Buffer  jbxwl::utf8_to_sjis(void* ptr, size_t len)
{
    return _convert_codepage(ptr, len, CP_UTF8, _JBXWL_CP_SJIS);
}


/**
Buffer  jbxwl::sjis_to_utf8_byStr(CString str)

文字列 str を UTF-8 に変換する．
- Unicode 構成: str の Unicode 文字列をそのまま UTF-8 に変換する．
- MBCS 構成: str のバイト列を CP932 として解釈し，UTF-8 に変換する（関数名どおり）．

@attention v1.5.3 までは Unicode 構成でも一度 ACP の CStringA に変換してから CP_THREAD_ACP として解釈していた．
@retval 変換結果（vldsz は終端 NUL を含まない）．空，不正な入力の場合は init_Buffer()．
*/
Buffer  jbxwl::sjis_to_utf8_byStr(CString str)
{
    if (str.IsEmpty()) return init_Buffer();

#ifdef _UNICODE
    return _wide_to_codepage((LPCWSTR)str, str.GetLength(), CP_UTF8);
#else
    return sjis_to_utf8((void*)(LPCSTR)str, (size_t)str.GetLength());
#endif
}


/**
Buffer  jbxwl::sjis_to_utf8(void* ptr, size_t len)

CP932 の文字列 ptr（len バイト）を UTF-8 に変換する．

@attention v1.5.3 より後の版では vldsz は終端 NUL を含まない有効バイト数（以前は終端を含む値，ただし実質不定）．
@attention v1.5.3 より後の版ではロケールに依存せず CP932 として解釈し，不正なバイト列は失敗とする．
@retval 変換結果．失敗時は init_Buffer()（buf==NULL）．
*/
Buffer  jbxwl::sjis_to_utf8(void* ptr, size_t len)
{
    return _convert_codepage(ptr, len, _JBXWL_CP_SJIS, CP_UTF8);
}



/////////////////////////////////////////////////////////////////
// File

/**
unsigned long int  jbxwl::file_size_t(LPCTSTR fn)

ファイルのサイズを返す．内部では 64ビットでサイズを取得する．

@retval 0以上  ファイルのサイズ（バイト）．
@retval 0      fn が NULL，ファイル情報の取得に失敗，またはサイズが unsigned long で表現できない（4GiB 以上）．
               サイズ 0 のファイルと区別する必要がある場合は file_exist_t() 等を併用すること．
*/
unsigned long int  jbxwl::file_size_t(LPCTSTR fn)
{
    if (fn==NULL) return 0;

    struct _stat64 stbuf;
    if (_tstat64(fn, &stbuf)!=0) return 0;
    if (stbuf.st_size<0 || (unsigned __int64)stbuf.st_size>(unsigned __int64)ULONG_MAX) return 0;

    return (unsigned long int)stbuf.st_size;
}


BOOL  jbxwl::file_exist_t(LPCTSTR fn)
{
    BOOL ret = FALSE;
    if (fn==NULL) return FALSE;

#ifdef _UNICODE
    FILE* fp = tfopen(fn, _T("rb"));
    if (fp!=NULL) {
        ret = TRUE;
        fclose(fp);
    }
#else
    ret = file_exist((char*)fn);
#endif

    return ret;
}


CString  jbxwl::get_file_name_t(LPCTSTR str)
{
    CString buf = _T("");

#ifdef _UNICODE
    char* mbstr = ts2mbs(str);
    char* fn = get_file_name(mbstr);
    buf = mbs2ts(fn);
    ::free(mbstr);
#else
    char* fn = get_file_name((char*)str);
    buf = (LPTSTR)fn;
#endif

    return buf;
}


CString  jbxwl::make_file_path_t(LPCTSTR str)
{
    CString buf = _T("");

#ifdef _UNICODE
    char* mbstr = ts2mbs(str);
    //char* pn = make_file_path(mbstr);
    char* pn = get_file_path(mbstr);
    buf = mbs2ts(pn);
    ::free(mbstr);
    ::free(pn);
#else
    //char* pn = make_file_path((char*)str);
    char* pn = get_file_path((char*)str);
    buf = (LPTSTR)pn;
    ::free(pn);
#endif

    return buf;
}


CString jbxwl::cut_file_extension_t(LPCTSTR str)
{
    CString buf = _T("");

#ifdef _UNICODE
    char* mbstr = ts2mbs(str);
    char* pn = cut_file_extension(mbstr);   // 要free
    buf = mbs2ts(pn);
    ::free(mbstr);
    ::free(pn);
#else
    char* pn = cut_file_extension((char*)str);
    buf = (LPTSTR)pn;
    ::free(pn);
#endif

    return buf;
}



/*
static BOOL  _has_trailing_separator(LPCTSTR str)

文字列の最後の「文字」がパス区切り（\ または /）かどうかを文字単位で判定する．
MBCS ビルドでは _tcsdec (_mbsdec) で 1文字戻るので，Shift-JIS の 2バイト目の 0x5C を区切りと誤認しない．
Unicode ビルドではワイド文字で判定するので誤認は起きない．
*/
static BOOL  _has_trailing_separator(LPCTSTR str)
{
    if (str==NULL || str[0]==_T('\0')) return FALSE;

    LPCTSTR end  = str + _tcslen(str);
    LPCTSTR last = _tcsdec(str, end);
    if (last==NULL) return FALSE;

    // MBCS の 2バイト文字の場合，last は先行バイトを指し last+1!=end となる
    return (last+1==end && (*last==_T('\\') || *last==_T('/')));
}


/**
tList*  jbxwl::get_dir_files_t(LPCTSTR dirn)

ディレクトリ dirn 直下のエントリ（ファイル，ディレクトリ，再解析ポイント自身）のパスを列挙する．
"." と ".." は含まない．dirn の末尾に区切り文字があってもなくてもよい．

@param  dirn  ディレクトリ名．
@return パスを lp->ldat.val に格納したリスト（マルチバイト文字列）．要 del_all_tList()．
@retval NULL  dirn が NULL/空，ディレクトリが存在しない/空，またはメモリ確保に失敗した．
*/
tList*  jbxwl::get_dir_files_t(LPCTSTR dirn)
{
    if (dirn==NULL || dirn[0]==_T('\0')) return NULL;

    tList* lp = NULL;
    tList* ln = NULL;

    CString base = dirn;
    if (!_has_trailing_separator(dirn)) base += _T("\\");
    CString pattern = base + _T("*");

    WIN32_FIND_DATA  FindFileData;
    HANDLE hFind = FindFirstFile((LPCTSTR)pattern, &FindFileData);
    if (hFind==INVALID_HANDLE_VALUE) return NULL;

    do {
        if (_tcscmp(FindFileData.cFileName, _T(".")) && _tcscmp(FindFileData.cFileName, _T(".."))) {
            CString path  = base + FindFileData.cFileName;
            char*   mbstr = ts2mbs((LPCTSTR)path);
            tList*  lt    = NULL;
            if (mbstr!=NULL) {
                lt = add_tList_node_str(ln, NULL, mbstr);
                ::free(mbstr);
            }
            if (lt==NULL) {             // 変換またはメモリ確保の失敗
                del_all_tList(&lp);
                lp = NULL;
                break;
            }
            ln = lt;
            if (lp==NULL) lp = ln;
        }
    } while (FindNextFile(hFind, &FindFileData));

    FindClose(hFind);
    return lp;
}


/**
tList*  jbxwl::get_dir_files_rcsv_t(LPCTSTR dirn)

ディレクトリ dirn 以下のエントリのパスを再帰的に列挙する．

再帰するのはディレクトリだけで，再解析ポイント（ジャンクション，シンボリックリンク等）のディレクトリは
リンク自身を列挙するが，リンク先は再帰検索しない（循環による無限再帰を防ぐため）．

@param  dirn  ディレクトリ名．
@return パスを lp->ldat.val に格納したリスト．要 del_all_tList()．
@retval NULL  エントリが無い，またはエラー．
*/
tList*  jbxwl::get_dir_files_rcsv_t(LPCTSTR dirn)
{
    tList* lp = get_dir_files_t(dirn);
    if (lp==NULL) return NULL;

    tList* last = lp;
    while (last->next!=NULL) last = last->next;     // 再帰前のリスト末尾．これより後（子の結果）は走査しない

    tList* lt = lp;
    while (lt!=NULL) {
        tList* next = (lt==last) ? NULL : lt->next;

        CString path = mbs2ts((char*)lt->ldat.val.buf);
        DWORD   attr = GetFileAttributes((LPCTSTR)path);
        if (attr!=INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) && !(attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            tList* lc = get_dir_files_rcsv_t((LPCTSTR)path);
            if (lc!=NULL) add_tList_end(lp, lc);
        }
        lt = next;
    }

    return lp;
}


/**
tList*  jbxwl::read_index_tList_file_t(LPCTSTR fn, char cc)

read_index_tList_file() の TCHAR 版．

@retval NULL  fn が NULL または空文字列，ファイル名の変換に失敗，または読み込みに失敗した．
*/
tList*  jbxwl::read_index_tList_file_t(LPCTSTR fn, char cc)
{
    if (fn==NULL || fn[0]==_T('\0')) return NULL;

    char* pathstr = ts2mbs(fn);
    if (pathstr==NULL) return NULL;

    tList* lt = read_index_tList_file(pathstr, cc);
    ::free(pathstr);

    return lt;
}



/////////////////////////////////////////////////////////////////
// Tools

CString  jbxwl::numbering_name_t(LPCTSTR fmt, int n)
{
    TCHAR  fname[LNAME];

    sntprintf(fname, LNAME-1, fmt, n);  
    CString ret = fname;
    return ret;
}


CString  jbxwl::get_tstr_param_tList(tList* lt, char* key, LPCTSTR dflt)
{
    Buffer buf = buffer_key_tList(lt, key, 1);
    if (buf.buf!=NULL) {
        CString ret = mbs2ts((char*)buf.buf);
        free_Buffer(&buf);
        return ret;
    }
    return (CString)dflt;
}



/////////////////////////////////////////////////////////////////
// locale

void  jbxwl::setResourceLocale(void)
{
    CString locale = LoadString_byID(IDS_STR_LOCALE);
    _tsetlocale(LC_ALL, (LPCTSTR)locale);
    return;
}


void  jbxwl::setSystemLocale(LPCTSTR locale)
{
    _tsetlocale(LC_ALL, locale);
    return;
}


CString  jbxwl::getResourceLocale(void)
{
    CString locale = LoadString_byID(IDS_STR_LOCALE);
    return locale;
}



////////////////////////////////////////////////////////////////////////////////////////
// User

// Lib
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "imagehlp.lib")


CString  jbxwl::GetCurrentUserHomeFolder(void)
{
    HANDLE  token;
    DWORD   size = (DWORD)LMESG;
    TCHAR   dirn[LMESG];
    CString ret = _T("");

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return ret;
    BOOL rslt = GetUserProfileDirectory(token, dirn, &size);
    CloseHandle(token);

    if (rslt && size<=LMESG) ret = dirn;
    return ret;
}


CString  jbxwl::GetDefaultUserHomeFolder(void)
{
    DWORD  size = (DWORD)LMESG;
    TCHAR  dirn[LMESG];
    CString ret = _T("");

    BOOL rslt = GetDefaultUserProfileDirectory(dirn, &size);    
    if (rslt && size<=LMESG) ret = dirn;
    return ret;
}


CString  jbxwl::MakeWorkingFolderPath(LPCTSTR fnm, BOOL local, LPCTSTR dir, BOOL make)
{
    CString path = GetCurrentUserHomeFolder();

    if (local) path += _T("\\AppData\\Local");
    else       path += _T("\\AppData\\Roaming");

    if (dir!=NULL) path += dir;
    else           path += _T("\\");

    if (make) {
        char* mbstr = ts2mbs(path);
        MakeSureDirectoryPathExists(mbstr);
        ::free(mbstr);
    }
    if (fnm!=NULL) path += fnm;

    return path;
}


CString  jbxwl::GetProgramFolder(void)
{
    char* path = GetProgramFolderA();

    CString ret = mbs2ts(path);
    ::free(path);

    return ret;
}


char*  jbxwl::GetProgramFolderA(void)
{
    TCHAR  dirn[LMESG];

    GetModuleFileName(NULL, dirn, (DWORD)LMESG);    // エラーは敢えて無視    
    //
    char* path = ts2mbs(dirn);
    int   len  = (int)strlen(path);

    for (int i=1; i<len; i++) {
        if (path[len-i-1]=='\\') {
            path[len-i] = '\0';
            break;
        }
    }

    return path;
}


CString  jbxwl::GetCurrentFolder(void)
{
#ifdef _UNICODE
    TCHAR   dirn[LMESG];
    GetCurrentDirectory(LMESG, dirn);

#else
    char    dirn[LMESG];
    GetCurrentDirectory(LMESG, dirn);

#endif

    CString folder = dirn;
    return folder;
}



////////////////////////////////////////////////////////////////////////////////////////
// メッセージ 

// 自ウィンドウにメッセージを送る
void  jbxwl::SendWinMessage(UINT mesg, WPARAM wparam, LPARAM lparam)
{
    CWinApp* app = AfxGetApp();
    if (app!=NULL) {
        CWnd* wnd = app->m_pMainWnd;
        if (wnd!=NULL) wnd->SendMessage(mesg, wparam, lparam);
    }
}



///////////////////////////////////////////////////////////////////////////////////////////////////////////
//  Dialog

// メッセージ Dialog
int  jbxwl::MessageDLG(LPCTSTR ttl, LPCTSTR msg, UINT type, HWND hWnd)
{
    int ret = ::MessageBox(hWnd, msg, ttl, type);
    return ret;
}



///////////////////////////////////////////////////////////////////////////////
// Clipboard

void  jbxwl::SaveToClipboard_byStr(CString data)
{
    if (data.IsEmpty()) return;

    SaveToClipboard(CStringA(data).GetBuffer(), CStringA(data).GetLength());
}


/**
void  jbxwl::SaveToClipboard(void* ptr, size_t len)

len バイトのデータ ptr を CF_TEXT としてクリップボードに設定する．終端 NUL は自動的に付加する．

クリップボードの所有者には，アプリケーションのメインウィンドウ（AfxGetMainWnd()）を使用する．
有効な所有者ウィンドウが無い場合は，既存のクリップボードを変更せずに何もしない
（OpenClipboard(NULL) の後に EmptyClipboard() を呼ぶと所有者が NULL になり，SetClipboardData() が失敗するため）．
*/
void  jbxwl::SaveToClipboard(void* ptr, size_t len)
{
    if (ptr==NULL || len>=(size_t)-1) return;      // len+1 のオーバーフロー防止

    // 所有者ウィンドウ
    HWND  hWnd = NULL;
    CWnd* wnd  = AfxGetMainWnd();
    if (wnd!=NULL) hWnd = wnd->GetSafeHwnd();
    if (hWnd==NULL || !::IsWindow(hWnd)) return;

    HGLOBAL hMem = ::GlobalAlloc(GHND, len + 1);    // GHND はゼロ初期化．末尾 1バイトが終端 NUL
    if (hMem==NULL) return;

    char* pszptr = (char*)::GlobalLock(hMem);
    if (pszptr==NULL) {
        ::GlobalFree(hMem);
        return;
    }
    memcpy(pszptr, ptr, len);
    pszptr[len] = '\0';
    ::GlobalUnlock(hMem);

    if (!::OpenClipboard(hWnd)) {
        ::GlobalFree(hMem);
        return;
    }
    if (!::EmptyClipboard() || ::SetClipboardData(CF_TEXT, hMem)==NULL) {
        ::GlobalFree(hMem);                         // 所有権は OS に移っていない
    }
    ::CloseClipboard();

    return;
}



///////////////////////////////////////////////////////////////////////////////////////////////////////////
//  Key Event

void  jbxwl::SendKeyAction(WORD key, SENDKEY_Action action)
{
    INPUT  input;

    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    input.ki.wScan = MapVirtualKeyW(key, 0);
    input.ki.dwFlags = KEYEVENTF_EXTENDEDKEY;

    if (action==SENDKEY_TapAction || action==SENDKEY_DownAction) {
        SendInput(1, &input, sizeof(INPUT));
    }
    if (action==SENDKEY_TapAction || action==SENDKEY_UpAction) {
        input.ki.dwFlags |= KEYEVENTF_KEYUP;
        SendInput(1, &input, sizeof(INPUT));
    }
}


//
void  jbxwl::SendKeyActionTap(WORD key1, WORD key2)
{
    SendKeyAction(key1, SENDKEY_DownAction);
    SendKeyAction(key2, SENDKEY_TapAction);
    SendKeyAction(key1, SENDKEY_UpAction);
}


//
void  jbxwl::SendKeyActionTap(WORD key1, WORD key2, WORD key3)
{
    SendKeyAction(key1, SENDKEY_DownAction);
    SendKeyAction(key2, SENDKEY_DownAction);
    SendKeyAction(key3, SENDKEY_TapAction);
    SendKeyAction(key2, SENDKEY_UpAction);
    SendKeyAction(key1, SENDKEY_UpAction);
}


/**
return TRUE:  com の処理は完了した．
       FALSE: com の処理はまだ完了していない．
*/
BOOL  jbxwl::DoSystemKeyAction(LPCTSTR com, BOOL child)
{
    if (com==NULL) return TRUE; 

    //
    if      (!tcscmp(com, _T("UP"))) {
        SendKeyActionTap(VK_UP);
    }
    else if (!tcscmp(com, _T("DOWN"))) {
        SendKeyActionTap(VK_DOWN);
    }
    else if (!tcscmp(com, _T("RIGHT"))) {
        SendKeyActionTap(VK_RIGHT);
    }
    else if (!tcscmp(com, _T("LEFT"))) {
        SendKeyActionTap(VK_LEFT);
    }
    else if (!tcscmp(com, _T("NEXT")) || !tcscmp(com, _T("TAB"))) {
        SendKeyActionTap(VK_TAB);
    }
    else if (!tcscmp(com, _T("BACK"))) {
        SendKeyActionTap(VK_LSHIFT, VK_TAB);
    }
    else if (!tcscmp(com, _T("ENTER"))) {
        SendKeyActionTap(VK_RETURN);
    }
    else if (!tcscmp(com, _T("MENU")) || !tcscmp(com, _T("ALT"))) {
        SendKeyActionTap(VK_LMENU);
    }   
    else if (!tcscmp(com, _T("ESC"))) {
        SendKeyActionTap(VK_ESCAPE);
    }
    //
    else if (!tcscmp(com, _T("CHANGE"))) {
        SendKeyActionTapCtrl(VK_F6);
    }
    else if (!tcscmp(com, _T("CLOSE"))) {
        if (child) SendKeyActionTapAlt(VK_F4);
        else       SendKeyActionTapCtrl(VK_F4);
    }
    //
    else {
        return FALSE;
    }

    return TRUE;    
}



////////////////////////////////////////////////////////////////////////////////////////
// Mouse Cursor

static TCHAR* MouseCursolTable[] = {
    IDC_APPSTARTING,    // 標準の矢印カーソルと小さい砂時計カーソル
    IDC_ARROW,          // 標準の矢印カーソル
    IDC_CROSS,          // 十字カーソル
    IDC_HAND,           // Windows 2000：ハンドカーソル
    IDC_HELP,           // ヘルプカーソル（矢印と疑問符）
    IDC_IBEAM,          // アイビーム（縦線）カーソル
    IDC_NO,             // 禁止カーソル（円に左上から右下への斜線）
    IDC_SIZEALL,        // 4 方向の矢印カーソル
    IDC_SIZENESW,       // 右上と左下を指す両方向矢印カーソル
    IDC_SIZENS,         // 上下を指す両方向矢印カーソル
    IDC_SIZENWSE,       // 左上と右下を指す両方向矢印カーソル
    IDC_SIZEWE,         // 左右を指す両方向矢印カーソル
    IDC_UPARROW,        // 上を指す垂直の矢印カーソル
    IDC_WAIT,           // 砂時計カーソル
    IDI_APPLICATION,    // アプリケーションアイコン
    IDI_ASTERISK,       // 情報アイコン（吹き出しの中に i）
    IDI_EXCLAMATION,    // 感嘆符のアイコン
    IDI_HAND,           // ストップマークのアイコン（米国の歩行者用信号の赤と同じで、手を開いて制止しているデザインです）
    IDI_QUESTION,       // 疑問符のアイコン
    IDI_WINLOGO,        // Windows ロゴのアイコン
    NULL
};


TCHAR*  jbxwl::GetMouseCursorType()
{
    CURSORINFO ci;

    ci.cbSize = sizeof(CURSORINFO);
    GetCursorInfo(&ci);

    if (ci.flags!=0) {
        TCHAR** table = MouseCursolTable;
        while (*table!=NULL) {
            if (ci.hCursor==LoadCursor(NULL, (LPTSTR)*table)) return *table;
            table++;
        }
        return NULL;
    }

    return NULL;
}



////////////////////////////////////////////////////////////////////////////////////////
//  Timer

/**
unsigned short jbxwl::GetMsecondsTimer()

1分計．0-59999ms を返す．
*/
unsigned short jbxwl::GetMsecondsTimer()
{
    SYSTEMTIME tm;
    GetLocalTime(&tm);

    unsigned short nm = tm.wSecond*(unsigned short)1000 + tm.wMilliseconds;
    return nm;
}


/**
unsigned short jbxwl::GetMsecondsLapTimer(unsigned short pm, unsigned short* nt)

ラップタイムを返す．

@code
    unsigned short ctime;
    frame_timer += GetMsecondsLapTimer(lap_timer, &ctime);
    lap_timer = ctime;
@endcode
*/
unsigned short jbxwl::GetMsecondsLapTimer(unsigned short pm, unsigned short* nt)
{
    SYSTEMTIME tm;
    GetLocalTime(&tm);

    unsigned short nm  = tm.wSecond*(unsigned short)1000 + tm.wMilliseconds;
    unsigned short ret;
    if (pm>nm) ret = nm + ((unsigned short)60000 - pm);
    else       ret = nm - pm;

    if (nt!=NULL) *nt = nm;
    return ret;
}



////////////////////////////////////////////////////////////////////////////////////////
//  Process/Thread

/**
void  jbxwl::WinSystem(char* command, DWORD flag, BOOL wait)

command を新しいプロセスとして起動する．wait が TRUE ならプロセスの終了を待つ．
プロセスの起動に失敗した場合は何もしない．
*/
void  jbxwl::WinSystem(char* command, DWORD flag, BOOL wait)
{
    if (command==NULL) return;

    STARTUPINFOA sinfo;
    PROCESS_INFORMATION pinfo;

    memset(&sinfo, 0, sizeof(sinfo));
    memset(&pinfo, 0, sizeof(pinfo));
    sinfo.cb = sizeof(sinfo);
    //sinfo.wShowWindow = SW_HIDE;

    if (!CreateProcessA(NULL, (LPSTR)command, NULL, NULL, FALSE, flag, NULL, NULL, &sinfo, &pinfo)) return;

    CloseHandle(pinfo.hThread);
    if (wait) WaitForSingleObject(pinfo.hProcess, INFINITE);
    CloseHandle(pinfo.hProcess);

    return;
}



////////////////////////////////////////////////////////////////////////////////////////
// EventHandler

EventHandler::EventHandler(void)
{
    m_handle   = NULL;
    m_wait_err = 0;
}


EventHandler::EventHandler(BOOL manual, BOOL initial, LPCTSTR hname, LPSECURITY_ATTRIBUTES sec)
{
    m_handle   = NULL;  
    m_wait_err = 0;
    create(manual, initial, hname, sec);
}


void  EventHandler::clear(void)
{
    if (m_handle!=NULL) {
        CloseHandle(m_handle);
        m_handle = NULL;
    }
    m_wait_err = 0;

    return;
}


HANDLE  EventHandler::create(BOOL manual, BOOL initial, LPCTSTR hname, LPSECURITY_ATTRIBUTES secu)
{
    if (m_handle!=NULL) return NULL;

    m_handle = CreateEvent(secu, manual, initial, hname);
    return m_handle;
}


/**
BOOL  EventHandler::wait(DWORD msec=INFINITE)

    m_wait_err：
        WAIT_OBJECT_0
        WAIT_TIMEOUT
        WAIT_FAILED
        WAIT_ABANDONED
*/
BOOL  EventHandler::wait(DWORD msec)
{
    m_wait_err = WAIT_FAILED;
    if (m_handle==NULL) return FALSE;

    m_wait_err = WaitForSingleObject(m_handle, msec);
    
    if (m_wait_err!=WAIT_OBJECT_0) return FALSE;
    return TRUE;
}


BOOL  EventHandler::wait(HANDLE handle, DWORD msec)
{
    m_wait_err = WAIT_FAILED;
    if (handle==NULL) return FALSE;

    m_wait_err = WaitForSingleObject(handle, msec);
    
    if (m_wait_err!=WAIT_OBJECT_0) return FALSE;
    return TRUE;
}

