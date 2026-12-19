//
// CvThumbNailDoc.cpp : インプリメンテーション ファイル
//

#include  "MFCBase.h"
#include  "vThumbNailDoc.h"
#include  "ProgressBarDLG.h"


#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif


using namespace jbxl;
using namespace jbxwl;


/////////////////////////////////////////////////////////////////////////////
// CvThumbNailDoc

IMPLEMENT_DYNCREATE(CvThumbNailDoc, CExDocument)

CvThumbNailDoc::CvThumbNailDoc()
{
    SetSize(THUMBNAIL_SIZE, THUMBNAIL_SIZE, 4, 2, 4, 12);
}


CvThumbNailDoc::~CvThumbNailDoc()
{
}



BEGIN_MESSAGE_MAP(CvThumbNailDoc, CRwGRDoc)
    //{{AFX_MSG_MAP(CvThumbNailDoc)
        // メモ - ClassWizard はこの位置にマッピング用のマクロを追加または削除します．
    //}}AFX_MSG_MAP
END_MESSAGE_MAP()



/////////////////////////////////////////////////////////////////////////////
// CvThumbNailDoc 診断

#ifdef _DEBUG
void CvThumbNailDoc::AssertValid() const
{
    CRwGRDoc::AssertValid();
}


//
void CvThumbNailDoc::Dump(CDumpContext& dc) const
{
    CRwGRDoc::Dump(dc);
}
#endif //_DEBUG



/////////////////////////////////////////////////////////////////////////////
// CvThumbNailDoc シリアライズ

void CvThumbNailDoc::Serialize(CArchive& ar)
{
    if (ar.IsStoring())
    {
        // TODO: この位置に保存用のコードを追加してください
    }
    else
    {
        // TODO: この位置に読み込み用のコードを追加してください
    }
}



/////////////////////////////////////////////////////////////////////////////
// CvThumbNailDoc コマンド

/**
CmnHead  CvThumbNailDoc::TranslateData()

msGraph の各スライスのサムネイルを xTNailOrder 列で並べた表示データを作る．

サムネイルの寸法は，画像ごとに長辺を THUMBNAIL_SIZE として縦横の両方を計算し直す（前の画像の寸法を持ち越さない）．
極小の画像や極端に細長い画像でも，サムネイルの各辺は 2ピクセル以上とする．

@retval chd.kind==HEADER_NONE の場合はエラー．chd.xsize に JBXL_GRAPH_NODATA_ERROR，JBXL_GRAPH_MEMORY_ERROR，
        JBXL_GRAPH_CANCEL のいずれかが入る．
*/
CmnHead  CvThumbNailDoc::TranslateData()
{
    int   i,  j, k;
    CmnHead  chd;
    init_CmnHead(&chd);

    if (msGraph.gp==NULL || msGraph.xs<=0 || msGraph.ys<=0 || msGraph.zs<=0) {
        chd.xsize = JBXL_GRAPH_NODATA_ERROR;
        return chd;
    }

    // サムネイルのサイズの再計算（縦横とも毎回計算する）
    int xsize = THUMBNAIL_SIZE;
    int ysize = THUMBNAIL_SIZE;
    if (msGraph.xs>msGraph.ys) ysize = (int)((__int64)THUMBNAIL_SIZE*msGraph.ys/msGraph.xs);
    else                       xsize = (int)((__int64)THUMBNAIL_SIZE*msGraph.xs/msGraph.ys);
    if (xsize<2) xsize = 2;     // (サイズ-1) で割るので 2 以上にする
    if (ysize<2) ysize = 2;
    SetSize(xsize, ysize, 0, 0, 0, 0);      // 0 の箇所は変化なし

    int cols = xTNailOrder;                 // 横に並べるサムネイルの数
    if (cols<=0) cols = 1;

    __int64 rows  = ((__int64)msGraph.zs + cols - 1)/cols + 1;
    __int64 ysz64 = rows*(yTNailSize + tNailBorder);
    if (ysz64<yClientSize) ysz64 = yClientSize;
    __int64 lsz64 = (__int64)xClientSize*ysz64;
    if (xClientSize<=0 || ysz64>INT_MAX || lsz64>INT_MAX) {
        chd.xsize = JBXL_GRAPH_MEMORY_ERROR;
        return chd;
    }

    colorMode = msGraph.color;
    chd.kind  = CT_DATA;
    chd.xsize = xClientSize;
    chd.ysize = (int)ysz64;
    chd.zsize = yClientSize; 
    chd.depth = 8;
    chd.bsize = 0;
    chd.buf   = NULL;
    chd.lsize = (int)lsz64;
    chd.grptr = (uByte*)malloc(chd.lsize);
    if (chd.grptr==NULL) {
        freeCmnHead(&chd);
        chd.xsize = JBXL_GRAPH_MEMORY_ERROR;
        return chd;
    }
    memset(chd.grptr, VIEW_8_MAX, chd.lsize);                 // バックを白にする

    // カウンタ
    CVCounter* counter = NULL;  // カウンタはここでは，delete禁止
    if (chd.zsize>10) {
        counter = GetUsableGlobalCounter();
        if (counter!=NULL) counter->SetMax(msGraph.zs*2/10);
    }

    // コントラスト調整のための最大値と最小値
    int min = SINTMAX;
    int max = SINTMIN;
    for (k=0; k<msGraph.zs; k++) {
        for (j=0; j<msGraph.ys; j++) {
            for (i=0; i<msGraph.xs; i++) {
                int v = (int)msGraph.point(i, j, k);
                min = Min(v, min);
                max = Max(v, max);
            }
        }
        if (counter!=NULL && k%10==0) {
            counter->StepIt();
            if (counter->isCanceled()) {        //  キャンセル
                freeCmnHead(&chd);
                chd.xsize = JBXL_GRAPH_CANCEL;
                return chd;
            }
        }
    }

    if (min>=0 && max<=VIEW_8_MAX && !ctrlCntrst) {
        max = VIEW_8_MAX;
        min = 0;
    }
    msGraph.max = (sWord)max;
    msGraph.min = (sWord)min;

    // 最大値と最小値が同じ（画素値が一定）場合は 0 で割らない（全て 0 として表示する）
    double range = (double)max - (double)min;

    RECT rect;
    int  ii, jj;
    for (k=0; k<msGraph.zs; k++) {
        rect.left   = (k%cols)*(xTNailSize + tNailBorder) + 1;
        rect.right  = rect.left + xTNailSize - 1;
        rect.top    = (k/cols)*(yTNailSize + tNailBorder) + 1;
        rect.bottom = rect.top  + yTNailSize - 1;

        for (i=rect.left-1; i<=rect.right +1; i++) CmnHeadBytePoint(chd, i, rect.top-1)    = 0;
        for (i=rect.left-1; i<=rect.right +1; i++) CmnHeadBytePoint(chd, i, rect.bottom+1) = 0;
        for (j=rect.top-1;  j<=rect.bottom+1; j++) CmnHeadBytePoint(chd, rect.left -1, j)  = 0;
        for (j=rect.top-1;  j<=rect.bottom+1; j++) CmnHeadBytePoint(chd, rect.right+1, j)  = 0;

        for (j=0; j<yTNailSize; j++) {
            jj = (int)((__int64)j*(msGraph.ys-1)/(yTNailSize-1));
            for (i=0; i<xTNailSize; i++) {
                ii = (int)((__int64)i*(msGraph.xs-1)/(xTNailSize-1));
                uByte pix = 0;
                if (range>0.0) pix = (uByte)(((double)msGraph.point(ii, jj, k)-min)/range*VIEW_8_MAX);
                CmnHeadBytePoint(chd, rect.left+i, rect.top+j) = pix;
            }
        }
        if (counter!=NULL && k%10==0) {
            counter->StepIt();
            if (counter->isCanceled()) {        // キャンセル
                freeCmnHead(&chd);
                chd.xsize = JBXL_GRAPH_CANCEL;
                return chd;
            }
        }
    }

    // 表示はモノクロ固定
    if (pView!=NULL) {
        pView->colorMode = GRAPH_COLOR_MONO;
        pView->maxYSize  = yMaxClientSize;
    }

    return  chd;
}


/**
    txs  サムネイルの Xサイズ（ピクセル）
    tys  サムネイルの Yサイズ（ピクセル）
    bds  サムネイル間のボーダサイズ（ピクセル）
    hrs  ウィンドウの初期横サイズ（サムネイルの個数で指定）
    vrs  ウィンドウの初期縦サイズ（サムネイルの個数で指定）

    0以下 が指定された場合は，値を変更しない．
*/
void  CvThumbNailDoc::SetSize(int txs, int tys, int bds, int hrs, int vrs, int ymx)
{
    if (txs>0) xTNailSize  = txs;
    if (tys>0) yTNailSize  = tys;
    if (bds>0) tNailBorder = bds;
    if (hrs>0) xTNailOrder = hrs;
    if (vrs>0) yTNailOrder = vrs;
    if (ymx>0) yMaxOrder   = Max(yTNailOrder, ymx);
            
    xClientSize    = (xTNailSize + tNailBorder)*xTNailOrder;
    yClientSize    = (yTNailSize + tNailBorder)*yTNailOrder;
    yMaxClientSize = (yTNailSize + tNailBorder)*yMaxOrder;
}


/**
int   CvThumbNailDoc::GetTNailNum(POINT pt)

座標 pt にあるサムネイルの番号（1〜msGraph.zs）を返す．サムネイルの外なら -1．
*/
int   CvThumbNailDoc::GetTNailNum(POINT pt)
{
    int cols = xTNailOrder;
    if (cols<=0) cols = 1;
    if (pt.x<0 || pt.y<0) return -1;

    int xx  = pt.x/(xTNailSize+ tNailBorder) + 1;  
    int yy  = pt.y/(yTNailSize+ tNailBorder) + 1;
    if (xx>cols) return -1;
    int ret = (yy - 1)*cols + xx; 

    if (ret<1 || ret>msGraph.zs) ret = -1;
    return ret;
}
