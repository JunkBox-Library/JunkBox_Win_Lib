//

#include "MFCio.h"

#include <io.h>         // _open_osfhandle
#include <fcntl.h>      // _O_RDONLY, _O_BINARY
#include <limits.h>     // INT_MAX
#include <sys/stat.h>   // _stat64


using namespace jbxl;
using namespace jbxwl;


/*
FILE_ID_INFO（Windows 8 以降）を targetver.h（_WIN32_WINNT=0x0600）を変更せずに使うための定義．
GetFileInformationByHandleEx() 自体は Windows Vista 以降で使用できる．FileIdInfo を指定して
未対応の環境で呼び出した場合は失敗する（その場合は 64ビットのファイル ID で判定する）．
*/
#define  _JBXWL_FILE_ID_INFO_CLASS   18      // FILE_INFO_BY_HANDLE_CLASS の FileIdInfo

typedef struct _jbxwl_file_id_info {
    ULONGLONG   VolumeSerialNumber;
    BYTE        FileId[16];
} _JBXWL_FILE_ID_INFO;


/*
static int  _is_same_file(HANDLE ha, HANDLE hb)

2つのハンドルが同一のファイル（別名，ハードリンクを含む）を指すかどうかを判定する．

両方のハンドルについて，128ビットのファイル ID（FileIdInfo．ボリュームのシリアル番号を含む）を取得できれば
それで比較する．どちらかで取得できない場合は，両方とも 64ビットのファイル ID（BY_HANDLE_FILE_INFORMATION）で
比較する（2つのファイルを必ず同じ方式で比較する）．

ReFS では 64ビットのファイル ID が一意でない場合がある．ただし ReFS は Windows 8 以降でしか使えず，
その環境では 128ビットの ID を取得できるので，通常は 64ビットの判定には戻らない．

@retval 1   同一のファイル．
@retval 0   別のファイル．
@retval -1  ファイル情報を取得できず判定できない（呼び出し側は別のファイルとはみなさない）．
*/
static int  _is_same_file(HANDLE ha, HANDLE hb)
{
    // 128ビットのファイル ID
    _JBXWL_FILE_ID_INFO ia, ib;
    memset(&ia, 0, sizeof(ia));
    memset(&ib, 0, sizeof(ib));
    if (GetFileInformationByHandleEx(ha, (FILE_INFO_BY_HANDLE_CLASS)_JBXWL_FILE_ID_INFO_CLASS, &ia, sizeof(ia)) &&
        GetFileInformationByHandleEx(hb, (FILE_INFO_BY_HANDLE_CLASS)_JBXWL_FILE_ID_INFO_CLASS, &ib, sizeof(ib))) {
        if (ia.VolumeSerialNumber==ib.VolumeSerialNumber && !memcmp(ia.FileId, ib.FileId, sizeof(ia.FileId))) return 1;
        return 0;
    }

    // 64ビットのファイル ID
    BY_HANDLE_FILE_INFORMATION ia2, ib2;
    if (!GetFileInformationByHandle(ha, &ia2) || !GetFileInformationByHandle(hb, &ib2)) return -1;
    if (ia2.dwVolumeSerialNumber==ib2.dwVolumeSerialNumber &&
        ia2.nFileIndexHigh==ib2.nFileIndexHigh && ia2.nFileIndexLow==ib2.nFileIndexLow) return 1;
    return 0;
}


/*
static FILE*  _handle2fp(HANDLE* hdl, int flags, const char* mode)

Win32 のファイルハンドルを FILE* に変換する．成功するとハンドルの所有権は FILE* に移り，*hdl は INVALID_HANDLE_VALUE になる．
*/
static FILE*  _handle2fp(HANDLE* hdl, int flags, const char* mode)
{
    int fd = _open_osfhandle((intptr_t)*hdl, flags);
    if (fd<0) return NULL;
    *hdl = INVALID_HANDLE_VALUE;            // 以後 fd が所有する

    FILE* fp = _fdopen(fd, mode);
    if (fp==NULL) _close(fd);               // ハンドルも閉じられる
    return fp;
}


/**
int  jbxwl::copyFileWithCounter(LPCTSTR src, LPCTSTR dst)

ファイル src を dst にコピーする（大きなファイルではプログレスバーを表示する）．

コピー先は切り詰める前に，コピー元と同一のファイル（別名，ハードリンクを含む）でないことを
開いたハンドルで確認し，そのハンドルのままコピーする（確認後の差し替えによる破壊を防ぐ）．

    戻り値： 正数 正常終了（コピーしたバイト数）
             -1   読み込みファイルが存在しない．またはサイズが 0．
             -2   読み込みファイルをオープンできない．
             -3   書き込みファイルをオープン（または切り詰め）できない．
             -4   読み込みファイルのサイズが大きすぎる（INT_MAX を超える）．コピー先は変更しない．
             -5   コピー元とコピー先が同一のファイル，または同一でないことを確認できない．コピー先は変更しない．
　　　　　
     　　　copyFPWithCounter からの戻り値
             -10  処理失敗（何も処理されていない？）
             -11  キャンセル
             -12  読み込み/書き込みに失敗（終了時の書き出し・クローズの失敗を含む）
             -13  指定されたバイト数まで処理されていない
*/
int  jbxwl::copyFileWithCounter(LPCTSTR src, LPCTSTR dst)
{
    if (src==NULL || dst==NULL) return -1;

    // サイズの確認（64ビット）
    struct _stat64 stbuf;
    if (_tstat64(src, &stbuf)!=0 || stbuf.st_size<=0) return -1;
    if (stbuf.st_size>(__int64)INT_MAX) return -4;

    // コピー元．コピー先を書き込み用に開けるように書き込みの共有も許可する（同一ファイルの検出のため）
    HANDLE hsrc = CreateFile(src, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hsrc==INVALID_HANDLE_VALUE) return -2;

    LARGE_INTEGER lsz;
    if (!GetFileSizeEx(hsrc, &lsz) || lsz.QuadPart<=0) {
        CloseHandle(hsrc);
        return -1;
    }
    if (lsz.QuadPart>(LONGLONG)INT_MAX) {
        CloseHandle(hsrc);
        return -4;
    }

    // コピー先．この時点では切り詰めない
    HANDLE hdst = CreateFile(dst, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hdst==INVALID_HANDLE_VALUE) {
        CloseHandle(hsrc);
        return -3;
    }
    BOOL existed = (GetLastError()==ERROR_ALREADY_EXISTS);

    // 既存のファイルなら同一ファイルでないことを確認する（新規作成したファイルはコピー元と同一になり得ない）
    if (existed) {
        int same = _is_same_file(hsrc, hdst);
        if (same!=0) {
            CloseHandle(hdst);
            CloseHandle(hsrc);
            return -5;
        }
    }

    // 確認したハンドルのまま切り詰める
    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    if (!SetFilePointerEx(hdst, zero, NULL, FILE_BEGIN) || !SetEndOfFile(hdst)) {
        CloseHandle(hdst);
        CloseHandle(hsrc);
        return -3;
    }

    FILE* sfp = _handle2fp(&hsrc, _O_RDONLY|_O_BINARY, "rb");
    if (sfp==NULL) {
        if (hsrc!=INVALID_HANDLE_VALUE) CloseHandle(hsrc);
        CloseHandle(hdst);
        return -2;
    }
    FILE* dfp = _handle2fp(&hdst, _O_WRONLY|_O_BINARY, "wb");
    if (dfp==NULL) {
        if (hdst!=INVALID_HANDLE_VALUE) CloseHandle(hdst);
        fclose(sfp);
        return -3;
    }

    int ret = copyFPWithCounter(sfp, dfp, (unsigned long int)lsz.QuadPart);

    if (fclose(dfp)!=0 && ret>0) ret = -2;      // 書き出し・クローズの失敗
    fclose(sfp);

    if (ret<=0) ret -= 10;
    return ret;
}



/**
int  jbxwl::copyFPWithCounter(FILE* src, FILE* dst, unsigned long int sz)

src の終端まで dst にコピーする．sz はコピーする総量（進捗表示の基準と，最後の照合に使用する）．

    戻り値： 正数 正常終了（コピーしたバイト数）
              0   処理失敗（何も処理されていない？ 引数が不正，sz が INT_MAX を超える，またはバッファの確保に失敗）
             -1   キャンセル
             -2 　読み込み/書き込みに失敗（部分書き込み，ferror，fflush の失敗を含む）
             -3   指定されたバイト数まで処理されていない（総量が sz と異なる，または INT_MAX を超える）
*/
int  jbxwl::copyFPWithCounter(FILE* src, FILE* dst, unsigned long int sz)
{
    if (src==NULL || dst==NULL) return 0;
    if (sz>(unsigned long int)INT_MAX) return 0;

    unsigned char* buf = (unsigned char*)malloc(MAXBUFSZ);
    if (buf==NULL) return 0;

    //
    // グローバルカウンタの生成
    CProgressBarDLG* counter = NULL;

    int count_max = 20;
    int count_intvl = (int)(sz/MAXBUFSZ/count_max);

    if (sz>MAXBUFSZ && count_intvl>0) { // MAXBUFSZ(4MiB) x count_max 以上の場合に進捗を表示する
        counter = new CProgressBarDLG(IDD_PROGBAR, NULL, TRUE); // ディスパッチャー有効
        if (counter!=NULL) { 
            SetGlobalCounter(counter);
            CString mesg;
            mesg.LoadString(IDS_STR_WRTNG_FILE);
            //
            char* mbstr = ts2mbs(mesg);
            counter->Start(0, mbstr);
            if (mbstr!=NULL) ::free(mbstr);
        }
    }

    if (counter!=NULL) {
        counter->SetMax(count_max);
        counter->SetPos(0);
    }

    //
    int  sum = 0;
    int  cnt = 0;
    int  err = 0;       // 0: 正常, -1: キャンセル, -2: 読み書きの失敗, -3: 総量の超過

    //
    while (err==0) {
        size_t rsz = fread(buf, 1, MAXBUFSZ, src);
        if (rsz>0) {
            if ((size_t)(INT_MAX-sum)<rsz) {
                err = -3;
                break;
            }
            size_t wsz = fwrite(buf, 1, rsz, dst);
            sum += (int)wsz;                    // 実際に書き込んだ量
            if (wsz!=rsz) {
                err = -2;                       // 部分書き込み
                break;
            }
        }
        if (rsz<MAXBUFSZ) {
            if (ferror(src)) err = -2;          // 読み込みエラー
            break;                              // 終端
        }

        cnt++;
        if (counter!=NULL) {
            if (cnt%count_intvl==0) {
                counter->StepIt();
                if (counter->isCanceled()) {
                    err = -1;                   // キャンセル
                    break;
                }
            }
        }
    }

    if (err==0 && fflush(dst)!=0) err = -2;

    // グローバルカウンタの削除
    if (counter!=NULL) {
        counter->Stop();
        ClearGlobalCounter();
        delete counter;
    }
    ::free(buf);

    //
    if (err!=0) return err;
    if (sum!=0 && (unsigned long int)sum!=sz) {
        DEBUG_ERROR("jbxwl::copyFPWithCounter(): WARNING: File Size is %lu, but Write Size is %d\n", sz, sum);
        return -3;
    }

    return sum;
}



int  jbxwl::writeGraphicFileWithCounter(LPCTSTR fname, MSGraph<sWord> vp, int frmt, BOOL mlt, int fn, int tn)
{
    // グローバルカウンタの生成
    CProgressBarDLG* counter = NULL;
    if (vp.zs>=10) {
        counter = new CProgressBarDLG(IDD_PROGBAR, NULL, TRUE); // ディスパッチャー有効
        if (counter!=NULL) { 
            SetGlobalCounter(counter);
            CString mesg;
            mesg.LoadString(IDS_STR_WRTNG_FILE);
            //
            char* mbstr = ts2mbs(mesg);
            counter->Start(0, mbstr);
            ::free(mbstr);
        }
    }

    //
    char* mbstr = ts2mbs(fname);
    int ret = writeGraphicFile(mbstr, vp, frmt, mlt, fn, tn, true);
    ::free(mbstr);

    // グローバルカウンタの削除
    if (counter!=NULL) {
        counter->Stop();
        ClearGlobalCounter();
        delete counter;
    }

    return ret;
}


