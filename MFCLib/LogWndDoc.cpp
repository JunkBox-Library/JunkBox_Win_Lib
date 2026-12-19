//
// LogWndDoc.cpp : CLogWndDoc クラスの実装
//

#include  "MFCBase.h"
#include  "LogWndDoc.h"
#include  "LogWndFrame.h"


#ifdef _DEBUG
#define new DEBUG_NEW
#endif


using namespace jbxl;
using namespace jbxwl;


// CLogWndDoc

IMPLEMENT_DYNCREATE(CLogWndDoc, CDocument)

BEGIN_MESSAGE_MAP(CLogWndDoc, CDocument)
END_MESSAGE_MAP()


// CLogWndDoc コンストラクション/デストラクション

CLogWndDoc::CLogWndDoc()
{
    //DEBUG_INFO("CONSTRUCTOR: CLogWndDoc\n");

    pFrame     = NULL;
    pView      = NULL;
    Title      = _T("");
    save_fname = _T("");
    binHexMode = TRUE;
//  m_locked   = FALSE;

    ringBuffer = new CLogRingBuffer(MAXLOGBUFFERLINE);
}


CLogWndDoc::CLogWndDoc(int bufsz, BOOL binhex)
{
    //DEBUG_INFO("CONSTRUCTOR: CLogWndDoc 2\n");

    pFrame     = NULL;
    pView      = NULL;
    Title      = _T("");
    save_fname = _T("");
    binHexMode = binhex;

    if (bufsz<=0) bufsz = MAXLOGBUFFERLINE;
    ringBuffer = new CLogRingBuffer(bufsz);
}


CLogWndDoc::~CLogWndDoc()
{
    DEBUG_INFO("DESTRUCTOR: CLogWndDoc: START\n");

    while(m_locked) ::Sleep(10);
    if (pView!=NULL) pView->unlock();

    CLogWndDoc::free();

    DEBUG_INFO("DESTRUCTOR: CLogWndDoc: END\n");
}


void  CLogWndDoc::free(void)
{
    if (ringBuffer!=NULL) {
        delete(ringBuffer);
        ringBuffer = NULL;
    }
}


BOOL CLogWndDoc::OnNewDocument()
{
    //DEBUG_INFO("CLogWndDoc::OnNewDocument():\n");
    if (!CDocument::OnNewDocument()) return FALSE;
    return TRUE;
}



///////////////////////////////////////////////////////////////////////////////
// CLogWndDoc シリアル化

void CLogWndDoc::Serialize(CArchive& ar)
{
    if (ar.IsStoring())
    {
        // TODO: 格納するコードをここに追加してください．
    }
    else
    {
        // TODO: 読み込むコードをここに追加してください．
    }
}



///////////////////////////////////////////////////////////////////////////////
// CLogWndDoc 診断

#ifdef _DEBUG
void CLogWndDoc::AssertValid() const
{
    CDocument::AssertValid();
}


void CLogWndDoc::Dump(CDumpContext& dc) const
{
    CDocument::Dump(dc);
}
#endif //_DEBUG



///////////////////////////////////////////////////////////////////////////////
// CLogWndDoc コマンド

void CLogWndDoc::DeleteContents(void)
{
    //CLogWndDoc::clear();
    //DEBUG_WARN("CLogWndDoc::DeleteContents: IN\n");
    CDocument::DeleteContents();
}


CLogWndView*  CLogWndDoc::GetView(void)
{
    //DEBUG_INFO("CLogWndDoc::GetView()：\n");
    POSITION pos = GetFirstViewPosition();
    while (pos!=NULL) {
        CLogWndView* pview = (CLogWndView*)GetNextView(pos);
        if (this==pview->GetDocument()) return pview;
    }
    return NULL;
}


void  CLogWndDoc::clear(void)
{
    save_fname = _T("");
    if (ringBuffer==NULL) return;

    // CCriticalSection の Lock() は取得できるまで待つ．取得に失敗した場合は処理しない
    CSingleLock lock(&criticalKey);
    if (!lock.Lock()) return;
    
    ringBuffer->clear();
    lock.Unlock();

    return;
}



///////////////////////////////////////////////////////////////////////////////

/**
int   CLogWndDoc::writeLogFile(void)

ログを save_fname に保存する．各行は有効長 vldsz に基づいて書き込む（バイナリデータを含んでもよい）．

@retval 0以上  書き込んだバイト数．
@retval -1     ファイル名が指定されていない，またはログバッファが無い．
@retval -2     ファイルを開けない，またはロックの取得に失敗した．
@retval -3     書き込み，メモリの確保，またはクローズに失敗した．
*/
int   CLogWndDoc::writeLogFile(void)
{
    if (save_fname==_T("") || ringBuffer==NULL) return -1;

    CSingleLock lock(&criticalKey);
    if (!lock.Lock()) return -2;
    
    int size = 0;
    FILE* fp = tfopen(save_fname, _T("wb"));
    if (fp==NULL) {
        lock.Unlock();
        return -2;
    }

    BOOL err = FALSE;
    for (int pos=0; pos<ringBuffer->getMaxLineY(); pos++) {
        if (ringBuffer->pBuf[pos].buf==NULL || ringBuffer->pBuf[pos].vldsz<=0) continue;

        Buffer buf = dup_Buffer(ringBuffer->pBuf[pos]);
        if (buf.buf==NULL) {
            err = TRUE;
            break;
        }
        if (ringBuffer->getKindData(pos)!=LOG_RB_BINARY_DATA) {
            if (buf.vldsz>0 && buf.buf[buf.vldsz-1]!='\n') cat_s2Buffer("\n", &buf);
        }
        if (buf.vldsz>0) {
            size_t wsz = fwrite((const char*)buf.buf, 1, (size_t)buf.vldsz, fp);
            if (wsz!=(size_t)buf.vldsz) err = TRUE;
            size += (int)wsz;
        }
        free_Buffer(&buf);
        if (err) break;
    }
    if (fclose(fp)!=0) err = TRUE;
    lock.Unlock();

    if (err) return -3;
    return size;
}


CString  CLogWndDoc::easyGetSaveFileName(LPCTSTR title, HWND hWnd) 
{   
    OPENFILENAME  ofn;
    TCHAR fn[MAX_PATH];
    CString str = _T(""); 

    memset(fn, 0, sizeof(fn));
    memset(&ofn, 0, sizeof(OPENFILENAME));

    ofn.lStructSize = sizeof(OPENFILENAME);
    ofn.hwndOwner = hWnd;
    ofn.Flags = 0;
    ofn.lpstrFile = fn;
    ofn.nMaxFile = sizeof(fn) / sizeof(fn[0]);
    ofn.lpstrTitle = title;

    BOOL ret = GetSaveFileName(&ofn);
    if (ret) str = fn;

    return str;
}



//////////////////////////////////////////////////////////////////////////////////////
// Print with Lock
//

void  CLogWndDoc::lprintBuffer(Buffer buf, int input)
{
    if (ringBuffer==NULL || pView==NULL || buf.buf==NULL) return;

    // CCriticalSection の Lock() は取得できるまで待つ．取得に失敗した場合はロック無しで続行しない
    CSingleLock lock(&criticalKey);
    if (!lock.Lock()) return;

    ringBuffer->putRingBuffer(buf, input);
    
    int lastPos = ringBuffer->getLastPosition();
    if (binHexMode && ringBuffer->getKindData(lastPos-1)==LOG_RB_BINARY_DATA) {
        ringBuffer->rewriteBinHexRingBuffer(lastPos-1, input);
    }
    lock.Unlock();

    InvalidateRect(pView->m_hWnd, NULL, FALSE);

    return;
}


void  CLogWndDoc::lprintString(char* msg, int input)
{
    if (ringBuffer==NULL || pView==NULL || msg==NULL) return;

    Buffer buf = make_Buffer_bystr(msg);
    lprintBuffer(buf, input);           // ロック付きの経路を使う（以前はロック無しの printBuffer() を呼んでいた）
    free_Buffer(&buf);

    return;
}


void  CLogWndDoc::lfprintFormat(int input, char* fmt, ...)
{
    if (ringBuffer==NULL || pView==NULL || fmt==NULL) return;

    // CCriticalSection の Lock() は取得できるまで待つ．取得に失敗した場合はロック無しで続行しない
    CSingleLock lock(&criticalKey);
    if (!lock.Lock()) return;

    va_list  args;
    va_start(args, fmt);
    ringBuffer->putRingFormat(input, fmt, args);
    va_end(args);
    
    lock.Unlock();

    InvalidateRect(pView->m_hWnd, NULL, FALSE);

    return;
}


void  CLogWndDoc::lprintFormat(char* fmt, ...)
{
    if (ringBuffer==NULL || pView==NULL || fmt==NULL) return;

    // CCriticalSection の Lock() は取得できるまで待つ．取得に失敗した場合はロック無しで続行しない
    CSingleLock lock(&criticalKey);
    if (!lock.Lock()) return;

    va_list  args;
    va_start(args, fmt);
    ringBuffer->putRingFormat(LOG_RB_MESG, fmt, args);
    va_end(args);
    
    lock.Unlock();

    InvalidateRect(pView->m_hWnd, NULL, FALSE);

    return;
}



///////////////////////////////////////////////////
// Print without Lock

void  CLogWndDoc::printBuffer(Buffer buf, int input)
{
    if (ringBuffer==NULL || pView==NULL || buf.buf==NULL) return;

    ringBuffer->putRingBuffer(buf, input);
    
    int lastPos = ringBuffer->getLastPosition();
    if (binHexMode && ringBuffer->getKindData(lastPos-1)==LOG_RB_BINARY_DATA) {
        ringBuffer->rewriteBinHexRingBuffer(lastPos-1, input);
    }

    InvalidateRect(pView->m_hWnd, NULL, FALSE);

    return;
}


void  CLogWndDoc::printString(char* msg, int input)
{
    if (ringBuffer==NULL || pView==NULL || msg==NULL) return;

    Buffer buf = make_Buffer_bystr(msg);
    printBuffer(buf, input);
    free_Buffer(&buf);

    return;
}


void  CLogWndDoc::fprintFormat(int input, char* fmt, ...)
{
    if (ringBuffer==NULL || pView==NULL || fmt==NULL) return;

    va_list  args;
    va_start(args, fmt);
    ringBuffer->putRingFormat(input, fmt, args);
    va_end(args);
    
    InvalidateRect(pView->m_hWnd, NULL, FALSE);

    return;
}


void  CLogWndDoc::printFormat(char* fmt, ...)
{
    if (ringBuffer==NULL || pView==NULL || fmt==NULL) return;

    va_list  args;
    va_start(args, fmt);
    ringBuffer->putRingFormat(LOG_RB_MESG, fmt, args);
    va_end(args);
    
    InvalidateRect(pView->m_hWnd, NULL, FALSE);

    return;
}
