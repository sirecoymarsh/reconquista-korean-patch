// ------------------------------------------------------------------------------------------------ 1.4 1단계 탐침 (설계_엔진현대화_1.4.md 5.2 P1~P5) — 시험 전용
// RECON_SEEDPROBE=<gid>|c<장>|o<order>: 예전 방식 감기(flowFast)가 그 노드의 here 쓰기를 지나는 순간, 도착 처리보다 먼저 저장 이미지를 떠서
//   (저장 지점 처리기 0x41e380(0,0) 을 직접 부르고 VM 스택 수를 되돌린 뒤 이미지의 맨 위 프레임 IP 에 8을 도로 더해) 저장기 0x41e9b0 으로
//   RECON_SEEDPROBE_DIR(기본 <게임>\seedprobe)\s<gid>.sav 에 쓴다. 그 뒤 here 12개를 적는다(P1 대조용).
// op 201/202: 「씨앗으로 감기」 켬/끔. 켜져 있고 파일이 있으면 다음 본편 점프는 시작을 그 gid 로 잡고(FCPrepare 의 startIdx),
//   FCLoop 결과 5 자리에서 start 다시 시작 대신 FCReplayReturn 과 같은 불러오기를 걸고(결과 2), 불러온 뒤 첫 FCLoop 에서
//   flowFast·flowWarmStage=fcStartStage, 0x494894=1 로 이어 감는다(P3). 불러온 뒤 here 12개도 적는다(P1).
// op 206/207/208: savedata\majiro_0101/0102/9997.sav 를 같은 불러오기로 건다(5a 세이브 호환 시험, 대기 중에). 먼저 savedata 를 검수용 폴더로 떼어 낸다(FCPath).
// 소리(P4): 점프 중 here 마다 채널 여섯의 재생 상태·자산 이름을 보고 바뀔 때만 적는다. 도착 때 소리·0x5123d0(P5)·기록 버퍼 해시를 적는다.
// 로그에는 숫자·자산 이름만. RECON_SEEDPROBE 가 없으면 op 밖에서는 아무것도 하지 않는다.
static bool spOn=false,spInit=false,spLoadMode=false,spTaken=false,spUse=false;static int spGid=-1,spState=0,spHereLeft=0;
static char spPath[MAX_PATH]{};static bool FCCopyTree(const std::wstring&,const std::wstring&);static bool FCFileThere(const char*);static LONGLONG spT0=0,spTLoad=0;static char spSnd[512]{};
static int spChapter=-1,spOrder=-1;static char spDir[MAX_PATH]{};
// RECON_SEEDPROBE=<gid> | c<장>(그 장의 첫 쪽 노드, kind 0) | o<order>(그 순번의 노드). 장·순번은 지도 표(fcNodes)가 있을 때 gid 로 바꾼다.
static void SeedProbeInit(){if(spInit)return;spInit=true;wchar_t v[64]{};if(GetEnvironmentVariableW(L"RECON_SEEDPROBE",v,64)<=0)return;
 if(v[0]==L'c')spChapter=_wtoi(v+1);else if(v[0]==L'o')spOrder=_wtoi(v+1);else spGid=_wtoi(v);spOn=spGid>=0||spChapter>=0||spOrder>0;
 if(GetEnvironmentVariableA("RECON_SEEDPROBE_DIR",spDir,MAX_PATH)<=0){WideCharToMultiByte(CP_ACP,0,root,-1,spDir,MAX_PATH,nullptr,nullptr);strcat_s(spDir,"\\seedprobe");}
 CreateDirectoryA(spDir,nullptr);char b[160];sprintf_s(b,"seed_probe on gid=%d chapter=%d order=%d",spGid,spChapter,spOrder);FCLog(b);}
static void SeedProbeResolve(){if(!spOn||spPath[0])return;
 if(spGid<0){int n=-1;if(spOrder>0&&spOrder-1<int(fcNodes.size()))n=spOrder-1;
  else if(spChapter>=0){for(int i=0;i<int(fcNodes.size());i++)if(fcNodes[i].chapter==spChapter&&fcNodes[i].kind==0){n=i;break;}}
  if(n<0){FCLog("seed_probe resolve failed");spOn=false;return;}spGid=fcNodes[n].gid;
  char b[160];sprintf_s(b,"seed_probe resolved node=%d order=%d chapter=%d kind=%d gid=%d",n,fcNodes[n].order,fcNodes[n].chapter,fcNodes[n].kind,spGid);FCLog(b);}
 sprintf_s(spPath,"%s\\s%d.sav",spDir,spGid);char b[80];sprintf_s(b,"seed_probe file gid=%d exists=%d",spGid,int(GetFileAttributesA(spPath)!=INVALID_FILE_ATTRIBUTES));FCLog(b);}
static int SpStat(int h){return h?((int(__cdecl*)(int))0x447bd0)(h):0;}
static void SeedProbeSound(char*out,size_t n){
 struct C{int h;const char*name;}c[5]={{*(int*)0x569620,(const char*)0x569640},{*(int*)0x56961c,(const char*)0x56994c},{*(int*)0x569624,(const char*)0x569a50},{*(int*)0x569628,(const char*)0x569b54},{*(int*)0x56962c,(const char*)0x569c58}};
 static const char*tag[5]={"bgm","l1","l2","l3","l4"};size_t at=0;out[0]=0;
 for(int i=0;i<5;i++){int st=SpStat(c[i].h);char nm[80]{};if(st){strncpy_s(nm,c[i].name,_TRUNCATE);for(char*p=nm;*p;p++)if((unsigned char)*p<0x21||(unsigned char)*p>0x7e)*p='?';}
  int k=sprintf_s(out+at,n-at,"%s%s=%s:%d",i?" ":"",tag[i],st?nm:"-",st);if(k>0)at+=k;}
 sprintf_s(out+at,n-at," v=%d loop=%d%d%d%d",SpStat(*(int*)0x569618),*(int*)0x569630!=0,*(int*)0x569634!=0,*(int*)0x569638!=0,*(int*)0x56963c!=0);}
static unsigned SeedProbeHist(){unsigned h=2166136261u;const unsigned char*p=(const unsigned char*)0x4f3a80;for(int i=0;i<40000;i++){h^=p[i];h*=16777619u;}return h;}
// 기록 버퍼(0x4f3a80, 40,000바이트)를 <폴더>\hist_<꼬리>.bin 으로(F: 의 탐침 폴더, 도입 장만), 글 상태 수 넷(0x4e85a8·ac·b0·b8, 0x4e85a8 은 이미지 0x4fdf64)
static int spArrivals=0;
static void SpDump(const char*tag){if(!spDir[0])return;char p[MAX_PATH];sprintf_s(p,"%s\\hist_%s.bin",spDir,tag);HANDLE h=CreateFileA(p,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,0,nullptr);
 if(h!=INVALID_HANDLE_VALUE){DWORD w=0;WriteFile(h,(const void*)0x4f3a80,40000,&w,nullptr);CloseHandle(h);}}
static void SpText(char*o,size_t n){const int*a=(const int*)0x4f3a60;sprintf_s(o,n,"text=%d,%d,%d,%d img=%d pre=%d,%d,%d,%d,%d,%d,%d,%d",*(int*)0x4e85a8,*(int*)0x4e85ac,*(int*)0x4e85b0,*(int*)0x4e85b8,*(int*)0x4fdf64,a[0],a[1],a[2],a[3],a[4],a[5],a[6],a[7]);}
// FCReplayReturn 의 불러오기 설정 그대로(경로·깃발 다섯·0x5123d8 목록 비우기·0x43ed20). 결과 2 는 부르는 쪽이 건다.
static void SeedProbeLoadFile(const char*path){strcpy_s((char*)0x4fd6c0,260,path);*(int*)0x5123d0=1;*(int*)0x5123dc=1;*(int*)0x5123e0=1;*(int*)0x4f3a68=0;*(int*)0x4f3a60=0;
 for(uintptr_t p=*(uintptr_t*)0x5123d8;p;){uintptr_t next=*(uintptr_t*)(p+0x30);((void(__cdecl*)(void*))0x449ceb)((void*)p);p=next;}*(uintptr_t*)0x5123d8=0;((void(__cdecl*)())0x43ed20)();}
static unsigned SpFnv(const char*p,size_t n){unsigned h=2166136261u;for(size_t i=0;i<n&&p[i];i++){h^=(unsigned char)p[i];h*=16777619u;}return h;}
static void SpAscii(char*p){for(;*p;p++)if((unsigned char)*p<0x21||(unsigned char)*p>0x7e)*p='?';}
static int spW=-1;
static void SpWCount(int&w,int&pos){const unsigned char*q=(const unsigned char*)0x4f3a80;w=0;pos=-1;for(int k=0;k<40000;k++){if(pos<0&&q[k])pos=k;if(k+4<40000&&q[k]==0x5c&&q[k+1]=='w'&&q[k+2]==0&&q[k+3]==5&&q[k+4]==0)w++;}}
static void SpWLog(const char*at,int id){int w,pos;SpWCount(w,pos);if(w==spW&&id)return;spW=w;char b[120];sprintf_s(b,"seed_probe w at=%s%d w=%d hpos=%d",at,id,w,pos);FCLog(b);}
// 설계 5.2 1안: 스택 수 기억 → 0x41e380(0,0) → 스택 수 되돌림 → 맨 위 프레임 IP +8 → 0x41e9b0(0x5123d0 은 앞뒤로 0, 끝나면 원래 값)
static void SeedProbeCapture(int gid){spTaken=true;char b[400];int on=*(int*)0x5123e0,can=*(int*)0x5123dc;
 if(!on||!can){sprintf_s(b,"seed_probe capture gid=%d skipped on=%d can=%d",gid,on,can);FCLog(b);return;}
 auto t=Now();int*task=*(int**)0x56e1a4;int sp=task[2];uintptr_t ipAbs=*(uintptr_t*)task;
 uintptr_t sc=((uintptr_t(__cdecl*)(uintptr_t))0x40a640)(ipAbs);int ipTask=sc?int(ipAbs-*(uintptr_t*)(sc+0xa4)):-1;
 ((void(__cdecl*)(int,int))0x41e380)(0,0);
 int*task2=*(int**)0x56e1a4;int spAfter=task2[2];task2[2]=sp;            // 처리기가 올린 결과 0(정수) 하나를 내린다
 int depth=*(int*)0x4fd858;int&ip=*(int*)(0x507c28+depth*0xa8);int ipBefore=ip;ip+=8;   // 처리기가 줄인 8 을 도로
 char nm[129]{};memcpy(nm,(const char*)(0x507ba8+depth*0xa8),128);unsigned nh=SpFnv(nm,128);SpAscii(nm);
 int d0=*(int*)0x5123d0;DeleteFileA(spPath);*(int*)0x5123d0=0;((void(__cdecl*)(const char*))0x41e9b0)(spPath);*(int*)0x5123d0=d0;
 WIN32_FILE_ATTRIBUTE_DATA fa{};bool ok=GetFileAttributesExA(spPath,GetFileExInfoStandard,&fa)!=0;
 SeedProbeSound(spSnd,sizeof spSnd);SpDump("cap");char tx[200];SpText(tx,sizeof tx);
 sprintf_s(b,"seed_probe capture %s hist=%08x",tx,SeedProbeHist());FCLog(b);
 sprintf_s(b,"seed_probe capture gid=%d ok=%d bytes=%lu sp=%d sp_after=%d same_task=%d depth=%d ip_task=%d ip_image=%d->%d ip_match=%d script=%s script_hash=%08x d0=%d ms=%.2f",
  gid,int(ok),ok?fa.nFileSizeLow:0ul,sp,spAfter,int(task==task2),depth,ipTask,ipBefore,ip,int(ip==ipTask),nm,nh,d0,Ms(t));FCLog(b);
 sprintf_s(b,"seed_probe sound at=capture %s",spSnd);FCLog(b);spHereLeft=12;SpWLog("capture",0);}
// FCVar 의 FV_HERE 쓰기(도착 처리보다 앞)
static void SeedProbeHere(int id){if(!spOn)return;
 if(flowFast.value&&id==spGid&&!spTaken&&!spUse)SeedProbeCapture(id);
 else if(spHereLeft>0){spHereLeft--;char b[120];sprintf_s(b,"seed_probe here=%d fast=%d skip=%d,%d,%d",id,flowFast.value,*(int*)0x494894,*(int*)0x494898,*(int*)0x4948a0);FCLog(b);}
 if(fcLoading)SpWLog("",id);
 if(fcLoading){char s[512];SeedProbeSound(s,sizeof s);if(strcmp(s,spSnd)){strcpy_s(spSnd,s);char b[600];sprintf_s(b,"seed_probe sound at=%d %s",id,s);FCLog(b);}}}
// 도착 처리 끝(「arrived」 로그 뒤)
static void SeedProbeArrived(int id){if(!spOn)return;SpWLog("arrived",0);char s[512];SeedProbeSound(s,sizeof s);strcpy_s(spSnd,s);char b[700];
 {char t[48],tx[200];sprintf_s(t,"arr%d_%s",++spArrivals,spUse?"seed":"old");SpDump(t);SpText(tx,sizeof tx);sprintf_s(b,"seed_probe arrived_text n=%d %s",spArrivals,tx);FCLog(b);}

 sprintf_s(b,"seed_probe arrived gid=%d mode=%s taken=%d ms=%.0f load_to_arrive_ms=%.0f d0=%d dc=%d e0=%d hist=%08x %s",id,spUse?"seed":"old",int(spTaken),spT0?Ms(spT0):-1.0,spUse&&spTLoad?Ms(spTLoad):-1.0,
  *(int*)0x5123d0,*(int*)0x5123dc,*(int*)0x5123e0,SeedProbeHist(),s);FCLog(b);spUse=false;spState=0;}
// FCPrepare: 본편 점프, 씨앗 감기 켜짐, 파일 있음, 길에 그 gid 가 있고 목표가 아니면 시작을 그 자리로
static void SeedProbePrepare(bool replay,const std::vector<int>&path,size_t&startIdx){SeedProbeInit();SeedProbeResolve();if(!spOn||replay)return;spUse=false;spState=0;spT0=Now();spTLoad=0;SpWLog("before",0);
 {char tx[200],b[300];SpText(tx,sizeof tx);sprintf_s(b,"seed_probe before %s hist=%08x d0=%d",tx,SeedProbeHist(),*(int*)0x5123d0);FCLog(b);}
 if(!spLoadMode||GetFileAttributesA(spPath)==INVALID_FILE_ATTRIBUTES)return;auto it=std::find(path.begin(),path.end(),spGid);
 if(it==path.end()||it+1==path.end()){FCLog("seed_probe prepare seed_not_on_path");return;}startIdx=size_t(it-path.begin());spUse=true;}
// FCLoop 결과 5 자리: 씨앗을 쓰면 불러오기를 걸고 2
static bool SeedProbeSchedule(){if(!spOn||!spUse)return false;SeedProbeLoadFile(spPath);*(int*)0x494888=2;spState=1;spTLoad=Now();char b[120];sprintf_s(b,"seed_probe scheduler_seed order=%d seed_gid=%d stage=%d",fcPending+1,spGid,fcStartStage);FCLog(b);return true;}
// FCLoop 들머리: 불러온 뒤 첫 걸음에서 감기를 잇는다
static void SeedProbeResume(){if(spState!=1)return;spState=2;char s[512];SeedProbeSound(s,sizeof s);strcpy_s(spSnd,s);
 flowFast.value=flowWarmStage=fcStartStage;fcStoryEntered=false;*(int*)0x494894=1;spHereLeft=12;SpWLog("loaded",0);
 int*task=*(int**)0x56e1a4;char b[700];sprintf_s(b,"seed_probe loaded ms=%.1f d0=%d dc=%d e0=%d sp=%d stage=%d hist=%08x",spTLoad?Ms(spTLoad):-1.0,*(int*)0x5123d0,*(int*)0x5123dc,*(int*)0x5123e0,task?task[2]:-1,fcStartStage,SeedProbeHist());FCLog(b);
 sprintf_s(b,"seed_probe sound at=loaded %s",s);FCLog(b);SpDump("loaded");char tx[200];SpText(tx,sizeof tx);sprintf_s(b,"seed_probe loaded %s",tx);FCLog(b);}
// WM_APP+80 op 200~219
static void SeedProbeOp(int op){SeedProbeInit();char b[160];
 if(op==201||op==202){spLoadMode=op==201;sprintf_s(b,"seed_probe load_mode=%d on=%d",int(spLoadMode),int(spOn));FCLog(b);return;}
 if(op>=206&&op<=208){static const char*slot[]={"savedata\\majiro_0101.sav","savedata\\majiro_0102.sav","savedata\\majiro_9997.sav"};const char*p=slot[op-206];
  if(!fcProtected){wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\savedata-review-%lu-%llu",root,GetCurrentProcessId(),GetTickCount64());fcSaveDir=path;   // 진짜 savedata 에는 안 쓴다
   if(!FCCopyTree(std::wstring(root)+L"\\savedata",fcSaveDir)){FCLog("seed_probe load_slot isolate_failed");return;}fcProtected=true;FCLog("savedata_isolated slot");}
  bool there=FCFileThere(p);sprintf_s(b,"seed_probe load_slot op=%d there=%d protected=%d",op,int(there),int(fcProtected));FCLog(b);
  if(!there)return;SeedProbeLoadFile(p);*(int*)0x49467c=1;fcConvert=2;return;}
 sprintf_s(b,"seed_probe op=%d unknown",op);FCLog(b);}
