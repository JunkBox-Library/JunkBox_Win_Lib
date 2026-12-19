
#include  "tools++.h"
#include  "NiJTextTool.h"


using namespace jbxl;
using namespace jbxwl;


//////////////////////////////////////////////////////////////////////////////////////////////////
// CNiJTextTool Class

CNiJTextTool::CNiJTextTool(void)
{
    posVect = (Vector<double>*)malloc(sizeof(Vector<double>)*NI_TOTAL_JOINT_NUM);
    rotQuat = (Quaternion<double>*)malloc(sizeof(Quaternion<double>)*NI_TOTAL_JOINT_NUM);
    jntAngl = NULL;
}



CNiJTextTool::~CNiJTextTool(void)
{
    DEBUG_INFO("DESTRUCTOR: CNiJTextTool\n");

    free_data();
}



void  CNiJTextTool::free_data(void)
{
    CBaseFrameTool::free_data();

    ::freeNull(jntAngl);
}



void  CNiJTextTool::clear_data(void)
{
    free_data();
}



///////////////////////////////////////////////////////////////////
//

/*
ジョイントデータ行（行頭が空白）を解析して jdat に格納する．

書式: " ジョイント名 px py pz qx qy qz qs [th]"
ジョイント名が L_ID-1 文字を超える場合や数値が 7個に満たない場合は，切り詰めや未初期化の値を使わずに
その行を無効 (joint==-1) とし，警告を出す．th（回転角）は省略可能で，省略時は 0.0．
*/
static void  _parse_jtext_joint_line(const char* line, NiJointData* jdat, int index)
{
    // 無効値で初期化しておく
    jdat->joint = -1;
    jdat->index = index;
    jdat->vect.init(-1.0);
    jdat->quat.init(-1.0);
    jdat->angl  = 0.0;
    if (line==NULL) return;

    // ジョイント名の切り出し
    const char* pnm = line;
    while (*pnm==' ' || *pnm=='\t') pnm++;
    const char* pen = pnm;
    while (*pen!='\0' && *pen!=' ' && *pen!='\t') pen++;
    size_t len = (size_t)(pen - pnm);
    if (len==0) return;
    if (len>=L_ID) {
        DEBUG_WARN("CNiJTextTool::readFile(): WARNING: too long joint name (%d bytes). line is ignored.\n", (int)len);
        return;
    }
    char jname[L_ID];
    memcpy(jname, pnm, len);
    jname[len] = '\0';

    // 数値の読み込み
    double px, py, pz, qx, qy, qz, qs, th = 0.0;
    int n = sscanf(pen, "%lf %lf %lf %lf %lf %lf %lf %lf", &px, &py, &pz, &qx, &qy, &qz, &qs, &th);
    if (n<7) {
        DEBUG_WARN("CNiJTextTool::readFile(): WARNING: invalid joint data line (%s). line is ignored.\n", jname);
        return;
    }
    if (n<8) th = 0.0;

    jdat->vect.set(px, py, pz);
    jdat->quat.set(qs, qx, qy, qz);
    jdat->angl  = th;
    jdat->joint = NiJointNum(jname);
    return;
}


// 1フレーム当たりのジョイント数の暫定の上限（単位: 個）．
// 書き出し (writeCurrentData) は最大 NI_TOTAL_JOINT_NUM 個なので，その 4倍を超えるファイルは異常として拒否する
// （1フレームのジョイント数 x フレーム数 の確保量を抑えるため）．
#define  NI_JTEXT_MAX_JOINTS_PER_FRAME  (NI_TOTAL_JOINT_NUM*4)


#define  _IS_JTEXT_TIME_LINE(b)   ((b)[0]>='0' && (b)[0]<='9')    // 行頭が数字の場合はフレーム時間
#define  _IS_JTEXT_JOINT_LINE(b)  ((b)[0]==' ')                   // 行頭が空白の場合はジョイントデータ



/**
BOOL  CNiJTextTool::readFile(FILE* fp)

JointsText ファイルを読み込む．

ファイルの終端（EOF）や読み込みエラーでは処理を終了し，無限ループにならないようにする．
1回目の走査で数えたフレームが 2回目の走査で揃わなかった場合は，読み込めたフレームまでとし，
余った領域は解放する．フレームが 1つも無い場合は FALSE を返す．
*/
BOOL  CNiJTextTool::readFile(FILE* fp)
{
    if (fp==NULL) return FALSE;

    clear_data();

    Buffer buf = make_Buffer(LDATA);    // Line 読み込み用バッファ
    if (buf.buf==NULL) return FALSE;

    // ファイルヘッダのチェック
    if (fgets_Buffer(&buf, fp)<=0 || strncmp(NI_JTXT_FILE_ID, (char*)buf.buf, strlen(NI_JTXT_FILE_ID))) {
        free_Buffer(&buf);
        return FALSE;
    }

    // フレーム数と（フレーム毎の最大の）ジョイント数を数える
    unsigned int frames = 0;
    int joints = 0;
    int jnum   = 0;
    while (fgets_Buffer(&buf, fp)>0) {
        if (_IS_JTEXT_TIME_LINE(buf.buf)) {
            if (frames==UINT_MAX) break;
            frames++;
            jnum = 0;
        }
        else if (_IS_JTEXT_JOINT_LINE(buf.buf) && frames>0) {
            if (jnum<INT_MAX) jnum++;
            joints = Max(joints, jnum);
        }
    }
    if (ferror(fp) || frames==0 || frames>(unsigned int)(INT_MAX/sizeof(NiFrameData))) {
        free_Buffer(&buf);
        return FALSE;
    }
    if (joints>NI_JTEXT_MAX_JOINTS_PER_FRAME) {     // 異常に多いジョイント数は拒否する
        DEBUG_WARN("CNiJTextTool::readFile(): WARNING: too many joints in a frame (%d).\n", joints);
        free_Buffer(&buf);
        return FALSE;
    }
    frames_num = frames;
    joints_num = joints;

    //
    // データ領域の確保
    //
    if (joints_num>0) {
        jointsData = (NiJointData*)malloc(sizeof(NiJointData)*joints_num);
        if (jointsData==NULL) {
            free_Buffer(&buf);
            clear_data();
            return FALSE;
        }
        memset(jointsData, 0, sizeof(NiJointData)*joints_num);
        clearJointsData(joints_num);
    }

    // Frame Data の格納先を作る（フレーム時間は読み込み時に設定する）
    framesData = makeFramesData((int)frames_num, joints_num, NULL);
    if (framesData==NULL) {
        free_Buffer(&buf);
        clear_data();
        return FALSE;
    }
    for (unsigned int i=0; i<frames_num; i++) {
        for (int j=0; j<framesData[i].jnum; j++) framesData[i].jdat[j].angl = 0.0;
    }

    if (posVect==NULL) posVect = (Vector<double>*)malloc(sizeof(Vector<double>)*NI_TOTAL_JOINT_NUM);
    if (rotQuat==NULL) rotQuat = (Quaternion<double>*)malloc(sizeof(Quaternion<double>)*NI_TOTAL_JOINT_NUM);
    if (posVect==NULL || rotQuat==NULL) {
        free_Buffer(&buf);
        clear_data();
        return FALSE;
    }
    clearVectorData(NI_TOTAL_JOINT_NUM);

    //
    // データの読み込み
    //
    if (fseek(fp, 0, SEEK_SET)!=0 || fgets_Buffer(&buf, fp)<=0) {   // ヘッダ行を読み飛ばす
        free_Buffer(&buf);
        clear_data();
        return FALSE;
    }

    __int64 prvms = 0;
    int  frm   = -1;                    // 読み込み中のフレーム
    int  jcnt  = 0;                     // 読み込み中のフレームのジョイント数
    while (fgets_Buffer(&buf, fp)>0) {
        if (_IS_JTEXT_TIME_LINE(buf.buf)) {
            if ((unsigned int)(frm+1)>=frames_num) break;     // 1回目の走査より多い場合は打ち切る
            frm++;
            jcnt = 0;

            // 時刻 (ms) は 64bit で計算し，累積が int の範囲を超えるファイルは拒否する
            __int64 nowms = _strtoi64((char*)buf.buf, NULL, 10);
            if (nowms<0 || nowms>INT_MAX) nowms = 0;
            if (frm==0) prvms = nowms;
            __int64 msec = nowms - prvms;
            if (msec<0) msec += 60000;  // + 60sec
            if (msec<0) msec = 0;
            prvms = nowms;

            if (frm==0) framesData[0].msec = 0;
            else {
                __int64 total = (__int64)framesData[frm-1].msec + msec;
                if (total>INT_MAX) {
                    DEBUG_ERROR("CNiJTextTool::readFile(): ERROR: frame time overflow.\n");
                    free_Buffer(&buf);
                    clear_data();
                    return FALSE;
                }
                framesData[frm].msec = (int)total;
            }
            framesData[frm].frmn = framesData[frm].msec;
        }
        else if (_IS_JTEXT_JOINT_LINE(buf.buf) && frm>=0) {
            if (jcnt<framesData[frm].jnum) {
                _parse_jtext_joint_line((char*)buf.buf, &framesData[frm].jdat[jcnt], frm);
                jcnt++;
            }
        }
        // その他の行（コメント等）は読み飛ばす
    }
    BOOL rerr = ferror(fp) ? TRUE : FALSE;
    free_Buffer(&buf);

    if (rerr || frm<0) {
        clear_data();
        return FALSE;
    }

    // 2回目の走査で読み込めたフレームが少ない場合は，余った領域を解放してフレーム数を減らす
    if ((unsigned int)(frm+1)<frames_num) {
        DEBUG_WARN("CNiJTextTool::readFile(): WARNING: frame number decreased (%u -> %d).\n", frames_num, frm+1);
        for (unsigned int i=(unsigned int)(frm+1); i<frames_num; i++) {
            if (framesData[i].jdat!=NULL) {
                ::free(framesData[i].jdat);
                framesData[i].jdat = NULL;
            }
        }
        frames_num = (unsigned int)(frm + 1);
    }

    //
    start_time = framesData[0].msec;
    stop_time  = framesData[frames_num-1].msec;
    exec_time  = stop_time - start_time;

    return TRUE;
}



void  CNiJTextTool::writeCurrentData(FILE* fp, unsigned short msec)
{
    if (fp==NULL) return;
    if (posVect==NULL || rotQuat==NULL) return;

    fprintf(fp, "%d\n", msec);

    for (int j=0; j<NI_TOTAL_JOINT_NUM; j++) {
        if (posVect[j].c>0 || rotQuat[j].c>0) {
            std::string jn = NiJointName(j);
            fprintf(fp, " %-10s %11.6f %11.6f %11.6f  ",    jn.c_str(),   posVect[j].x, posVect[j].y, posVect[j].z);
            fprintf(fp, "    %11.8f %11.8f %11.8f %11.8f",  rotQuat[j].x, rotQuat[j].y, rotQuat[j].z, rotQuat[j].s);
            if (jntAngl!=NULL) fprintf(fp, "    %11.6f",    jntAngl[j]*RAD2DEGREE);
            fprintf(fp, "\n");
        }
    }

    return;
}



void  CNiJTextTool::setPosVect(Vector<double>* pos, NiSDK_Lib lib, BOOL mirror)
{
    if (posVect==NULL) posVect = (Vector<double>*)malloc(sizeof(Vector<double>)*NI_TOTAL_JOINT_NUM);
    if (posVect==NULL) return;

    //
    for (int j=0; j<NI_TOTAL_JOINT_NUM; j++) {
        int n = Ni2SDKJointNum(j, lib);
        if (mirror && n>=0) n = NiSDKMirrorJointNum(n, lib);

        if (n>=0) {
            posVect[j] = pos[n];
            if (mirror) posVect[j].y = -posVect[j].y;
            //posVect[j].c = 1.0;
        }
        else {
            posVect[j].init(-1.0);
        }
    }

    return;
}



void  CNiJTextTool::setRotQuat(Quaternion<double>* rot, NiSDK_Lib lib, BOOL mirror)
{
    if (rotQuat==NULL) rotQuat = (Quaternion<double>*)malloc(sizeof(Quaternion<double>)*NI_TOTAL_JOINT_NUM);
    if (rotQuat==NULL) return;

    //
    for (int j=0; j<NI_TOTAL_JOINT_NUM; j++) {
        int n = Ni2SDKJointNum(j, lib);
        if (mirror && n>=0) n = NiSDKMirrorJointNum(n, lib);

        if (n>=0) {
            rotQuat[j] = rot[n];
            if (mirror) {
                rotQuat[j].x = -rotQuat[j].x;
                rotQuat[j].z = -rotQuat[j].z;
            }
            //rotQuat[j].c = 1.0;
        }
        else {
            rotQuat[j].init(-1.0);
        }
    }

    return;
}



void  CNiJTextTool::setJntAngl(double* agl, NiSDK_Lib lib, BOOL mirror)
{
    if (agl==NULL) {
        ::freeNull(jntAngl);
        return;
    }

    if (jntAngl==NULL) jntAngl = (double*)malloc(sizeof(double)*NI_TOTAL_JOINT_NUM);
    if (jntAngl==NULL) return;

    //
    for (int j=0; j<NI_TOTAL_JOINT_NUM; j++) {
        int n = Ni2SDKJointNum(j, lib);
        if (mirror && n>=0) n = NiSDKMirrorJointNum(n, lib);

        if (n>=0) {
            jntAngl[j] = agl[n];
        }
        else {
            jntAngl[j] = 0.0;
        }
    }

    return;
}



//
// 補間の時刻は start_time を基準とする．フレームが 1つの場合はそのフレームを返す．
//
NiJointData*  CNiJTextTool::getJointsData(int frmnum, int fps) 
{ 
    if (jointsData==NULL) return NULL;

    unsigned int f1, f2;
    double t = 0.0;
    if (!getInterpFrames(frmnum, fps, &f1, &f2, &t)) return NULL;

    //
    clearJointsData(joints_num);

    NiJointData* jdat1 = framesData[f1].jdat;
    NiJointData* jdat2 = framesData[f2].jdat;
    if (jdat1==NULL || jdat2==NULL) return NULL;

    for (int j=0; j<joints_num; j++) {
        if (jdat1[j].joint>=0) {
            for (int k=0; k<joints_num; k++) {
                if (jdat1[j].joint==jdat2[k].joint) {
                    jointsData[j].joint = jdat1[j].joint;
                    jointsData[j].index = frmnum;
                    jointsData[j].vect  = BSplineInterp4 (jdat1[j].vect, jdat2[k].vect, t);
                    jointsData[j].quat  = SlerpQuaternion(jdat1[j].quat, jdat2[k].quat, t);
                }
            }
        }
    }
    
    return jointsData;
}

