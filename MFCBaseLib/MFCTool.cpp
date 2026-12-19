//
// MFCTool.cpp : 実装ファイル
//

#include "MFCTool.h"


using namespace jbxwl;


////////////////////////////////////////////////////////////////////////////////////////
// MENU Tool
//

/**
    メニューでリソースID id を持つものを探す．
*/
CMenu*  jbxwl::GetMenu_byID(CMenu* pMenu, UINT id)
{
    if (pMenu==NULL) return NULL;

    UINT n = pMenu->GetMenuItemCount();
    for (UINT i=0; i<n; i++){
        if (pMenu->GetMenuItemID(i)==id) return pMenu;

        CMenu* pSub = GetMenu_byID(pMenu->GetSubMenu(i), id);
        if (pSub!=NULL) return pSub;
    }
    return NULL;
}



CMenu*  jbxwl::GetMenu_byStringID(CMenu* pMenu, UINT id)
{
    if (pMenu==NULL) return NULL;

    CString str = LoadString_byID(id);
    if (str=="" || str.IsEmpty()) return NULL;

    return GetMenu_byName(pMenu, str);
}



CMenu*  jbxwl::GetMenu_byName(CMenu* pMenu, LPCTSTR name)
{
    if (pMenu==NULL) return NULL;
    CString str;

    UINT n = pMenu->GetMenuItemCount();
    for (UINT i=0; i<n; i++){
        pMenu->GetMenuString(i, str, MF_BYPOSITION);
        if (str==(CString)name) return pMenu->GetSubMenu(i);

        CMenu* pSub = GetMenu_byName(pMenu->GetSubMenu(i), name);
        if (pSub!=NULL) return pSub;
    }
    return NULL;
}




////////////////////////////////////////////////////////////////////////////////////////
// プログラムの再起動
//

/**
void  jbxwl::RebootProgram(void)

自身を /waitpid 付きで起動し直してから，現在のアプリケーションを終了する．
実行ファイルのパスの取得や再起動先の起動に失敗した場合は，現在のアプリケーションを終了しない．
*/
void  jbxwl::RebootProgram(void)
{
    TCHAR path[MAX_PATH];
    DWORD len = GetModuleFileName(NULL, (LPTSTR)path, (DWORD)MAX_PATH);
    if (len==0 || len>=MAX_PATH) {      // 失敗，またはパスが切り詰められた
        DEBUG_ERROR("jbxwl::RebootProgram(): ERROR: failed to get module file name!!\n");
        return;
    }

    CString arg;
    arg.Format(_T("/waitpid %u"), GetCurrentProcessId());
    HINSTANCE hinst = ShellExecute(NULL, NULL, (LPCTSTR)path, (LPCTSTR)arg, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)hinst<=32) {           // 32 以下はエラー
        DEBUG_ERROR("jbxwl::RebootProgram(): ERROR: failed to execute program (%d)!!\n", (int)(INT_PTR)hinst);
        return;
    }

    SendWinMessage(WM_CLOSE);
}



/**
BOOL  jbxwl::WaitPidTerm(int tm)

コマンドライン引数 /waitpid で指定されたプロセスの終了を最大 tm 秒待つ（tm<0 の場合は無期限）．

@retval TRUE   /waitpid の指定が無い，プロセスを開けない（終了済み），またはプロセスが終了した．
@retval FALSE  タイムアウトした，または待機に失敗した（WAIT_FAILED）．
*/
BOOL  jbxwl::WaitPidTerm(int tm)
{
    DWORD pid = 0;

    for (int i=1; i<__argc; i++) {
        if (!tcscmp(__targv[i], _T("/waitpid"))) {
            if (i+1<__argc) {
                pid = ttoi(__targv[i+1]);
                break;
            }
        }
    }
    if (pid==0) return TRUE;

    // プロセスが既に終了している等で開けない場合は，終了済みとみなす（従来どおり）
    HANDLE hdl = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (hdl==NULL) return TRUE;

    DWORD msec = INFINITE;
    if (tm>=0) {
        unsigned __int64 ms = (unsigned __int64)tm*1000;
        if (ms<(unsigned __int64)INFINITE) msec = (DWORD)ms;
        else msec = INFINITE - 1;       // INFINITE（無期限）にならないように丸める
    }

    DWORD ret = WaitForSingleObject(hdl, msec);
    CloseHandle(hdl);

    if (ret==WAIT_OBJECT_0) return TRUE;
    return FALSE;                       // WAIT_TIMEOUT, WAIT_FAILED
}

