// Native in-client 이야기 지도 (story map) — Hardware Direct2D 1.1 + DirectWrite accelerated.
// Data storymap.bin (RKSM0002), art storymap\*.png (4x of 800x600).
// Jump preparation, review-save isolation, VM pause and the restart path are preserved identically.
#include <d2d1_1.h>
#include <dwrite_3.h>
#pragma comment(lib,"d2d1.lib")
#pragma comment(lib,"dwrite.lib")
#pragma comment(lib,"msimg32.lib")
#include "flow_vars.inc"
#include "flow_styles.inc"

struct FCInstruction {int parent,fall,taken,visual;};
struct FCChapter {std::wstring id,group,label,cell,extra,title;int page=0,day=0,scene0=0,scenes=0,choices=0,views=0,pages=0,readPages=0,readAny=0;float x0=0,y0=0,x1=0,y1=0;std::vector<int> nodes;};
struct FCNode {int chapter,gid,kind,order,scene=0,value=-1,owner=-1;std::wstring id,label,preview,speaker,text,searchKey;};
struct FCSelect {int gid,fallback;std::vector<std::pair<int,int>> choices;};
struct FCScene {int chapter,first,count,pages,choices,views,readPages=0,readAny=0;std::wstring bg,snippet;};
struct FCDeco {int page,kind;float x0,y0,x1,y1;COLORREF color;std::wstring main,sub;};
static std::vector<FCInstruction> fcCode;static std::vector<FCChapter> fcChapters;static std::vector<FCNode> fcNodes;static std::vector<std::pair<int,int>> fcEdges;static std::vector<FCSelect> fcSelections;
static std::vector<FCScene> fcScenes;static std::vector<FCDeco> fcDecos;static std::vector<int> fcGidNode;static bool fcLoadTried=false;
static std::unordered_map<int,std::vector<int>> fcOptions;
static int fcRoots[3]{},fcTarget=-1,fcVisual=-1,fcPending=-1;static std::unordered_map<int,int> fcRoute,fcValues;
static bool fcOpen=false,fcProtected=false,fcLoading=false,fcQueued=false;static HWND fcWindow=nullptr,fcSearch=nullptr;static std::wstring fcSaveDir,fcStatus;static DWORD fcOpenedTick=0;
static Variable fcVars[]={{FV_ACTIVE,0,0,0},{FV_HERE,0,0,0},{FV_BRANCH,0,0,0},{FV_SELECTION,0,0,0},{FV_ROOT0,0,0,0},{FV_ROOT1,0,0,0},{FV_ROOT2,0,0,0},{FV_BRANCH_VALID,0,0,0},{FV_CHAPTER,0,0,0},{FV_STYLE,0,0,0}};

static bool fcCoverChronicle=false;
static bool fcOverScene=false;
static bool fcReplay=false,fcReplayHasSave=false,fcReplayWasProtected=false,fcCover=false,fcTitleQueued=false,fcReturnWait=false;
static int fcReplayChapter=-1,fcReplayStage=0,fcConvert=0,fcReopen=0,fcReopenChapter=-1,fcHereBefore=-1;
static bool FCReplaying(){return fcReplay&&fcReplayStage>=1&&fcReplayStage<3;}
static bool FCLoadingActive(){return fcLoading;}
static ULONGLONG fcCoverSince=0,fcStoryTick=0,fcReplayPlayTick=0,fcReopenArm=0;static std::wstring fcCoverText;static wchar_t fcTitleBefore[256]{};
static const char FC_RETURN[]="savedata\\majiro_9996.sav";static const UINT FC_COVER_TIMER=0x7e61,FC_REOPEN_TIMER=0x7e62,WM_FCREOPEN=WM_APP+0x7e0;
enum {FC_IN_VM,FC_IN_WAIT,FC_IN_STEP};
static void FCReplayReturn(const char*why,int ctx);static void FCCover(bool on,const wchar_t*text=nullptr);
static bool FCReplayLeft(int gid){int n=gid>=0&&gid<int(fcGidNode.size())?fcGidNode[gid]:-1;return n>=0&&fcNodes[n].chapter!=fcReplayChapter;}
static void FCLog(const char*msg){if(logFile){fprintf(logFile,"inflow %s pid=%lu hwnd=%p\n",msg,GetCurrentProcessId(),Game());if(probe||perf||hitch)fflush(logFile);}}
static std::wstring FCWide(const std::string&s){int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);std::wstring v(n,L' ');if(n)MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),&v[0],n);return v;}

// ------------------------------------------------------------------------------------------------ 읽음 / 지금 (O(1) counters)
static std::vector<unsigned char> fcRead;static int fcHere=-1,fcReadDirty=0;static ULONGLONG fcReadSaved=0;
static bool FCIsRead(int n){return n>=0&&n<int(fcNodes.size())&&!fcRead.empty()&&((fcRead[n>>3]>>(n&7))&1);}
static void FCRebuildReadCounts(){
 for(auto&ch:fcChapters){ch.readPages=0;ch.readAny=0;}
 for(auto&sc:fcScenes){sc.readPages=0;sc.readAny=0;}
 for(int i=0;i<int(fcNodes.size());i++){
  if(!FCIsRead(i))continue;
  const auto&nd=fcNodes[i];
  fcChapters[nd.chapter].readAny++;
  fcScenes[nd.scene].readAny++;
  if(nd.kind==0){fcChapters[nd.chapter].readPages++;fcScenes[nd.scene].readPages++;}
 }
}
static void FCReadSave(){if(fcRead.empty()||!fcReadDirty)return;wchar_t p[MAX_PATH],t[MAX_PATH];swprintf_s(p,L"%s\\storymap-read.bin",root);swprintf_s(t,L"%s\\storymap-read.tmp",root);FILE*f=nullptr;if(_wfopen_s(&f,t,L"wb")||!f)return;int n=int(fcNodes.size());bool ok=fwrite("RKSR0001",1,8,f)==8&&fwrite(&n,4,1,f)==1&&fwrite(&fcHere,4,1,f)==1&&fwrite(fcRead.data(),1,fcRead.size(),f)==fcRead.size();fclose(f);if(ok&&MoveFileExW(t,p,MOVEFILE_REPLACE_EXISTING)){fcReadDirty=0;fcReadSaved=GetTickCount64();}}
static void FCReadLoad(){fcRead.assign((fcNodes.size()+7)/8,0);wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\storymap-read.bin",root);FILE*f=nullptr;if(!_wfopen_s(&f,p,L"rb")&&f){char magic[8]{};int n=0,here=-1;if(fread(magic,1,8,f)==8&&!memcmp(magic,"RKSR0001",8)&&fread(&n,4,1,f)==1&&n==int(fcNodes.size())&&fread(&here,4,1,f)==1){if(fread(fcRead.data(),1,fcRead.size(),f)==fcRead.size()&&here>=-1&&here<n)fcHere=here;else fcRead.assign(fcRead.size(),0);}fclose(f);}FCRebuildReadCounts();}
static int fcHereChapterLogged=-1;
static void FCMark(int gid){if(gid<0||gid>=int(fcGidNode.size()))return;int n=fcGidNode[gid];if(n<0)return;fcHere=n;BlMark(n);   // d2dbacklog.inc: 기록 고리
 if(perf&&logFile)fprintf(logFile,"inflow line order=%d kind=%d\n",fcNodes[n].order,fcNodes[n].kind);   // review tests (RECON_PERF): each line shown
 if(!FCIsRead(n)){
  fcRead[n>>3]|=(unsigned char)(1<<(n&7));fcReadDirty++;
  const auto&nd=fcNodes[n];
  fcChapters[nd.chapter].readAny++;fcScenes[nd.scene].readAny++;
  if(nd.kind==0){fcChapters[nd.chapter].readPages++;fcScenes[nd.scene].readPages++;}
 }
 if(logFile&&fcNodes[n].chapter!=fcHereChapterLogged){fcHereChapterLogged=fcNodes[n].chapter;fprintf(logFile,"inflow here chapter=%d order=%d\n",fcHereChapterLogged,fcNodes[n].order);if(probe||perf||hitch)fflush(logFile);}
 if(fcReadDirty>=40&&GetTickCount64()-fcReadSaved>15000)FCReadSave();}

// ------------------------------------------------------------------------------------------------ data
static bool fcSearchKeysBuilt=false;
static void FCBuildSearchKeys(){
 if(fcSearchKeysBuilt)return;fcSearchKeysBuilt=true;
 for(auto&n:fcNodes){
  if(n.kind!=0&&n.kind!=2)continue;
  n.searchKey.reserve(n.speaker.size()+1+n.text.size());
  for(wchar_t c:n.speaker)n.searchKey.push_back((wchar_t)towlower(c));
  n.searchKey.push_back(L' ');
  for(wchar_t c:n.text)n.searchKey.push_back((wchar_t)towlower(c));
 }
}
static bool FCLoad(){if(!fcNodes.empty())return true;if(fcLoadTried)return false;fcLoadTried=true;wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\storymap.bin",root);FILE*f=nullptr;_wfopen_s(&f,path,L"rb");if(!f)return false;fseek(f,0,SEEK_END);long length=ftell(f);fseek(f,0,SEEK_SET);if(length<40||length>64*1024*1024){fclose(f);return false;}std::vector<unsigned char>d(length);bool ok=fread(d.data(),1,length,f)==size_t(length);fclose(f);if(!ok||memcmp(d.data(),"RKSM0002",8))return false;size_t at=8;
 auto integer=[&](){if(at+4>d.size())throw 1;int v;memcpy(&v,d.data()+at,4);at+=4;return v;};auto text=[&](){int n=integer();if(n<0||n>65536||at+n>d.size())throw 1;auto v=FCWide(std::string((char*)d.data()+at,n));at+=n;return v;};
 try{int a=integer(),b=integer(),c=integer(),e=integer(),s=integer();if(a<1||a>1000000||b!=103||c!=44020||e<0||e>500||s<0||s>1000)throw 1;for(auto&r:fcRoots)r=integer();fcCode.reserve(a);for(int i=0;i<a;i++){FCInstruction x{integer(),integer(),integer(),integer()};if(x.parent>=a||x.fall>=a||x.taken>=a)throw 1;fcCode.push_back(x);}
  for(int i=0;i<b;i++){FCChapter x;x.id=text();x.group=text();x.label=text();fcChapters.push_back(x);}
  fcNodes.reserve(c);for(int i=0;i<c;i++){FCNode x{integer(),integer(),integer(),integer()};x.id=text();x.label=text();x.preview=text();if(x.chapter<0||x.chapter>=b||x.gid<0||x.gid>=a||x.order!=i+1)throw 1;fcChapters[x.chapter].nodes.push_back(i);fcNodes.push_back(x);}
  for(int i=0;i<e;i++){int from=integer(),to=integer();if(from<0||from>=b||to<0||to>=b)throw 1;fcEdges.push_back({from,to});}
  for(int i=0;i<s;i++){FCSelect x;x.gid=integer();x.fallback=integer();int n=integer();if(n<0||n>200)throw 1;for(int j=0;j<n;j++){int g=integer(),v=integer();x.choices.push_back({g,v});}fcSelections.push_back(x);}
  int ns=integer();if(ns<1||ns>20000)throw 1;for(int i=0;i<ns;i++){FCScene x{integer(),integer(),integer(),integer(),integer(),integer()};x.bg=text();x.snippet=text();if(x.chapter<0||x.chapter>=b||x.first<0||x.first+x.count>c)throw 1;fcScenes.push_back(x);}
  for(auto&n:fcNodes){n.scene=integer();n.value=integer();n.owner=integer();n.speaker=text();n.text=text();if(n.scene<0||n.scene>=ns||n.owner>=c)throw 1;}
  for(auto&ch:fcChapters){ch.page=integer();ch.x0=integer()/10.f;ch.y0=integer()/10.f;ch.x1=integer()/10.f;ch.y1=integer()/10.f;ch.day=integer();ch.scene0=integer();ch.scenes=integer();ch.cell=text();ch.extra=text();ch.title=text();if(ch.scene0<0||ch.scene0+ch.scenes>ns)throw 1;}
  int nd=integer();if(nd<0||nd>4000)throw 1;for(int i=0;i<nd;i++){FCDeco x{};x.page=integer();x.kind=integer();x.x0=integer()/10.f;x.y0=integer()/10.f;x.x1=integer()/10.f;x.y1=integer()/10.f;int col=integer();x.color=RGB((col>>16)&255,(col>>8)&255,col&255);x.main=text();x.sub=text();fcDecos.push_back(x);}
  if(at+8!=d.size()||memcmp(d.data()+at,"RKSMEND!",8))throw 1;
 }catch(...){fcCode.clear();fcChapters.clear();fcNodes.clear();fcEdges.clear();fcSelections.clear();fcScenes.clear();fcDecos.clear();FCLog("catalogue_rejected");return false;}
 fcGidNode.assign(fcCode.size(),-1);for(int i=0;i<int(fcNodes.size());i++)fcGidNode[fcNodes[i].gid]=i;
 for(auto&ch:fcChapters)for(int i:ch.nodes){int k=fcNodes[i].kind;if(k==0)ch.pages++;else if(k==1)ch.choices++;else if(k==3)ch.views++;}
 for(int i=0;i<int(fcNodes.size());i++){auto&n=fcNodes[i];if(n.kind!=2||n.owner<0)continue;auto&v=fcOptions[n.owner];if(std::none_of(v.begin(),v.end(),[&](int j){return fcNodes[j].value==n.value;}))v.push_back(i);}
 FCReadLoad();FCLog("catalogue_loaded");return true;}

#include "seedjump.inc"
// 도착 처리(예전 FCVar FV_HERE 안의 것을 뽑음): 감기 중 here 가 목표에 닿을 때, 그리고 씨앗이 목표 자신일 때 불러온 뒤 첫 FCLoop 에서(seedjump.inc)
static void FCArrive(int id){flowFast.value=flowWarmStage=0;fcStoryEntered=false;{LONGLONG ts=Now();FastStubFinish();sjStubMs=Ms(ts);}fcVars[0].value=0;flowMark.value=fcPending+1;flowArriveTick=GetTickCount64();fcLoading=false;probeShots=0;BlArrive(id);FCMark(id);FCCover(false);
 *(int*)0x494894=*(int*)0x494898=*(int*)0x4948a0=0;
 if(fcReplay){fcReplayStage=2;fcReplayPlayTick=GetTickCount64();if(!fcTitleBefore[0])wcsncpy_s(fcTitleBefore,titleWant,_TRUNCATE);GameTitle(L"레콩키스타 · 다시보기 중 · Esc 끝내기 · F11 이야기 흐름");}   // 13.6: 창 글자(ANSI 창) 대신 titleWant
 else if(fcProtected)GameTitle(L"레콩키스타 · 검수 중 (저장 보호) · F11 이야기 흐름");
 char buf[160];sprintf_s(buf,"arrived order=%d gid=%d protected=%d replay=%d",flowMark.value,id,fcProtected,int(fcReplay));FCLog(buf);SeedArrived(id);}   // 줄 모양은 예전 그대로(시간은 seed_split·jump_split)
static Variable* FCVar(uint32_t hash,const Variable*write=nullptr){for(auto&v:fcVars)if(v.hash==hash){if(write){int id=write->value;if(hash==FV_BRANCH){auto it=fcRoute.find(id);fcVars[7].value=it!=fcRoute.end();v.value=(it!=fcRoute.end()&&id>=0&&id<int(fcCode.size())&&it->second!=fcCode[id].fall)?1:0;}
 else if(hash==FV_SELECTION){auto it=fcValues.find(id);v.value=it==fcValues.end()?0:it->second;}
 else if(hash==FV_HERE){v.value=id;fcStoryTick=GetTickCount64();
  if(flowFast.value){*(int*)0x494894=1;if(flowWarmStage==2)fcStoryEntered=true;}
  SeedHere(id);   // seedjump.inc: 기록 되돌리기 확인, 감기 시간, 생성기 찍기(도착 처리보다 앞)
  if(!flowFast.value&&fcReplay&&fcReplayStage>=2&&FCReplayLeft(id)){if(fcReplayStage==2)FCReplayReturn("chapter_end",FC_IN_VM);return &v;}
  if(!flowFast.value){if(fcNodes.empty())FCLoad();FCMark(id);}
  if(flowFast.value&&fcVisual>=0&&id==fcVisual){flowFast.value=flowWarmStage=1;fcStoryEntered=false;FastStubFinish();}
  if(flowFast.value&&id==fcTarget)FCArrive(id);}
 else v.value=write->value;}return &v;}return nullptr;}

// ------------------------------------------------------------------------------------------------ review save isolation (v17)
static bool FCSavedPath(const wchar_t*input,std::wstring&out){if(!fcProtected||!input)return false;wchar_t absolute[1024],base[1024];if(!GetFullPathNameW(input,1024,absolute,nullptr))return false;swprintf_s(base,L"%s\\savedata\\",root);size_t n=wcslen(base);if(_wcsnicmp(absolute,base,n)!=0)return false;out=fcSaveDir+L"\\"+(absolute+n);return true;}
static std::string FCPath(const char*input){if(!fcProtected||!input)return input?input:"";wchar_t w[1024];if(!MultiByteToWideChar(CP_ACP,0,input,-1,w,1024))return input;std::wstring mapped;if(!FCSavedPath(w,mapped))return input;char v[2048];if(!WideCharToMultiByte(CP_ACP,0,mapped.c_str(),-1,v,2048,nullptr,nullptr))return input;return v;}
using FCOpenFn=void*(__cdecl*)(const char*,const char*);static FCOpenFn fcOldFopen;
static bool GlyphCacheOpen(const std::string& path,const char* mode,void* caller);
static void* __cdecl FCFopen(const char*p,const char*m){auto path=FCPath(p);if(fcProtected&&path!=p&&logFile&&m&&strpbrk(m,"wa+")){fprintf(logFile,"inflow savedata_write mode=%s redirected=1\n",m);if(probe||perf||hitch)fflush(logFile);}if(!GlyphCacheOpen(path,m,_ReturnAddress()))return nullptr;return fcOldFopen(path.c_str(),m);}
using FCPathFn=char*(__cdecl*)(char*);static FCPathFn fcOldPath;static char* __cdecl FCEnginePath(char*p){char*q=fcOldPath(p);static std::string mapped;auto v=FCPath(q);if(v==q)return q;mapped=std::move(v);return &mapped[0];}
static HANDLE WINAPI FCCreateFile(LPCSTR p,DWORD a,DWORD s,LPSECURITY_ATTRIBUTES t,DWORD d,DWORD f,HANDLE h){auto v=FCPath(p);return CreateFileA(v.c_str(),a,s,t,d,f,h);}
static BOOL WINAPI FCDeleteFile(LPCSTR p){auto v=FCPath(p);return DeleteFileA(v.c_str());}
static BOOL WINAPI FCCopyFile(LPCSTR a,LPCSTR b,BOOL fail){auto x=FCPath(a),y=FCPath(b);return CopyFileA(x.c_str(),y.c_str(),fail);}
static HANDLE WINAPI FCFindFirst(LPCSTR p,LPWIN32_FIND_DATAA d){auto v=FCPath(p);return FindFirstFileA(v.c_str(),d);}
static bool FCCopyTree(const std::wstring&from,const std::wstring&to){if(!CreateDirectoryW(to.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;WIN32_FIND_DATAW data{};HANDLE h=FindFirstFileW((from+L"\\*").c_str(),&data);if(h==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND;bool ok=true;do{if(!wcscmp(data.cFileName,L".")||!wcscmp(data.cFileName,L".."))continue;if(data.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT){ok=false;break;}auto a=from+L"\\"+data.cFileName,b=to+L"\\"+data.cFileName;if(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)ok=FCCopyTree(a,b);else ok=CopyFileW(a.c_str(),b.c_str(),TRUE)!=FALSE;if(!ok)break;}while(FindNextFileW(h,&data));FindClose(h);return ok;}
static bool FCPrepare(int node,bool replay=false,bool isolate=true){if(node<0||node>=int(fcNodes.size()))return false;
 if(!fcProtected&&isolate){if(!replay||fcSaveDir.empty()){wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\savedata-review-%lu-%llu",root,GetCurrentProcessId(),GetTickCount64());fcSaveDir=path;if(!FCCopyTree(std::wstring(root)+L"\\savedata",fcSaveDir)){fcStatus=L"검수용 저장 폴더를 만들 수 없어 이동하지 않았습니다.";return false;}}
  fcProtected=true;FCLog(replay?"savedata_isolated replay":"savedata_isolated");}
 std::vector<int>path;int p=fcNodes[node].gid;while(p>=0&&path.size()<=fcCode.size()){path.push_back(p);p=fcCode[p].parent;}if(path.size()>fcCode.size())return false;std::reverse(path.begin(),path.end());fcRoute.clear();fcValues.clear();for(size_t i=0;i+1<path.size();i++)fcRoute[path[i]]=path[i+1];for(auto&s:fcSelections){int v=s.fallback;for(auto b:s.choices){auto it=fcRoute.find(b.first);if(it!=fcRoute.end()&&it->second==fcCode[b.first].fall){v=b.second;break;}}fcValues[s.gid]=v;}
 size_t startIdx=0;
 if(replay&&int(fcCode.size())==FC_STYLE_CODE){int ch=fcNodes[node].chapter,first=ch>=0&&ch<int(std::size(FC_CHAPTER_FIRST))?FC_CHAPTER_FIRST[ch]:-1;
  auto itFirst=std::find(path.begin(),path.end(),first);if(itFirst!=path.end())startIdx=size_t(itFirst-path.begin());}
 SeedPick(replay,path,startIdx);   // seedjump.inc: 길에서 가장 깊은 씨앗(있으면 startIdx = 그 자리, sjGid). S 의 here 는 다시 돌지 않으므로 화면 전환점은 S 뒤부터 센다
 fcVisual=-1;for(size_t i=startIdx+(sjGid>=0?1:0);i+1<path.size();i++)if(fcCode[path[i]].visual)fcVisual=path[i];
 fcStartStage=(fcVisual>=0&&!testNoStage2)?2:1;fcTarget=fcNodes[node].gid;   // testNoStage2: review tests only (ReconquistaHD.cpp)
 fcVars[9].value=0;if(replay&&int(fcCode.size())==FC_STYLE_CODE){size_t at=startIdx;static std::unordered_map<int,int> styleAt;
  if(styleAt.empty()){for(auto&c:FC_STYLE_CALLS)styleAt[c[0]]=c[1];for(int g:FC_STYLE_VIEWS)styleAt[g]=0;}
  for(size_t i=at;i-->0;){auto it=styleAt.find(path[i]);if(it==styleAt.end())continue;int v=it->second;
   if(!v){auto pick=fcValues.find(path[i]);v=pick!=fcValues.end()&&pick->second>=0&&pick->second<int(std::size(FC_STYLE_VIEW))?FC_STYLE_VIEW[pick->second]:0;}
   fcVars[9].value=v;break;}}
 fcVars[8].value=replay?fcNodes[node].chapter+1:0;fcPending=node;for(int i=0;i<3;i++)fcVars[4+i].value=path.front()==fcRoots[i];if(!fcVars[4].value&&!fcVars[5].value&&!fcVars[6].value)return false;fcVars[0].value=1;fcLoading=true;fcQueued=true;return true;}
using FCLoopFn=int(__cdecl*)();static FCLoopFn fcOldLoop;
static int __cdecl FCLoop(){
 if(fcConvert){*(int*)0x494888=fcConvert;fcConvert=0;}
 if(fcReopen==2){fcReopen=3;fcReopenArm=GetTickCount64();SetTimer(fcWindow,FC_REOPEN_TIMER,50,nullptr);}
 if(fcReplay&&fcReplayStage==2&&titleShownTick>fcReplayPlayTick)FCReplayReturn("title_shown",FC_IN_STEP);
 SeedResume();   // seedjump.inc: 씨앗을 불러온 뒤 첫 걸음
 int result=fcOldLoop();BlLoopResult(result);   // d2dbacklog.inc: 보통 불러오기(2)·처음부터(5)면 기록 고리를 비운다
 if(fcConvert&&result==5){result=fcConvert;fcConvert=0;*(int*)0x494888=result;}
 if(fcReopen==1&&(result==2||result==5))fcReopen=2;
 if(fcTitleQueued&&result==5){fcTitleQueued=false;strcpy_s((char*)0x513430,260,"start");fcVars[0].value=0;flowFast.value=flowWarmStage=0;fcStoryEntered=false;FastStubFinish();configVisibleVar.value=0;FCLog("replay_to_title");return 5;}
 if(fcQueued&&fcPending>=0&&result==5&&SeedSchedule()){fcQueued=false;fcStoryEntered=false;flowMark.value=0;configVisibleVar.value=0;return 2;}
 if(fcQueued&&fcPending>=0&&result==5){fcQueued=false;sjTSched=Now();strcpy_s((char*)0x513430,260,"start");flowFast.value=flowWarmStage=fcStartStage;fcStoryEntered=false;flowMark.value=0;configVisibleVar.value=0;char b[120];sprintf_s(b,"scheduler_restart order=%d result=%d chapter=%d style=%d stage=%d",fcPending+1,result,fcVars[8].value-1,fcVars[9].value,fcStartStage);FCLog(b);return 5;}return result;}
static bool FCInputMessage(UINT m){return (m>=WM_KEYFIRST&&m<=WM_KEYLAST)||(m>=WM_MOUSEFIRST&&m<=WM_MOUSELAST)||m==WM_INPUT||m==WM_COMMAND||m==WM_TIMER;}

// ------------------------------------------------------------------------------------------------ 다시보기: save, cover, return
static bool FCFileThere(const char*rel){auto p=FCPath(rel);return GetFileAttributesA(p.c_str())!=INVALID_FILE_ATTRIBUTES;}
static bool FCAtTitle(){return titleShownTick>fcStoryTick;}
static bool FCSaveReturn(){if(!*(int*)0x5123dc){FCLog("replay_return_save none");return false;}
 {auto p=FCPath(FC_RETURN);DeleteFileA(p.c_str());}
 *(int*)0x5123d0=0;((void(__cdecl*)(const char*))0x41e9b0)(FC_RETURN);*(int*)0x5123d0=0;
 bool ok=FCFileThere(FC_RETURN);char b[80];sprintf_s(b,"replay_return_save ok=%d protected=%d",int(ok),int(fcProtected));FCLog(b);return ok;}
static void FCCover(bool on,const wchar_t*text){if(!fcWindow)return;
 if(on){fcCover=true;fcCoverSince=GetTickCount64();fcCoverText=text?text:L"";if(!IsWindowVisible(fcWindow)){RECT r{};GetClientRect(Game(),&r);MoveWindow(fcWindow,0,0,r.right,r.bottom,TRUE);ShowWindow(fcWindow,SW_SHOWNA);}
  SetWindowPos(fcWindow,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);InvalidateRect(fcWindow,nullptr,FALSE);UpdateWindow(fcWindow);SetTimer(fcWindow,FC_COVER_TIMER,500,nullptr);return;}
 if(!fcCover)return;fcCover=false;fcOverScene=false;KillTimer(fcWindow,FC_COVER_TIMER);fcCoverText.clear();if(!fcOpen){ShowWindow(fcWindow,SW_HIDE);SetFocus(Game());}}
static void FCReplayReturn(const char*why,int ctx){if(!fcReplay||fcReplayStage==3)return;fcReplayStage=3;fcProtected=fcReplayWasProtected;fcHere=fcHereBefore;
 bool load=fcReplayHasSave&&FCFileThere(FC_RETURN);FCCover(true,L"원래 자리로 돌아가는 중…");
 if(load){strcpy_s((char*)0x4fd6c0,260,FC_RETURN);*(int*)0x5123d0=1;*(int*)0x5123dc=1;*(int*)0x5123e0=1;*(int*)0x4f3a68=0;*(int*)0x4f3a60=0;
  for(uintptr_t p=*(uintptr_t*)0x5123d8;p;){uintptr_t next=*(uintptr_t*)(p+0x30);((void(__cdecl*)(void*))0x449ceb)((void*)p);p=next;}*(uintptr_t*)0x5123d8=0;((void(__cdecl*)())0x43ed20)();}
 else fcTitleQueued=true;
 int code=load?2:5;if(ctx==FC_IN_WAIT){*(int*)0x49467c=1;fcConvert=code;}else *(int*)0x494888=code;
 fcReopen=1;fcReopenChapter=fcReplayChapter;if(fcTitleBefore[0]){GameTitle(fcTitleBefore);fcTitleBefore[0]=0;}
 char b[120];sprintf_s(b,"replay_return why=%s load=%d ctx=%d chapter=%d",why,int(load),ctx,fcReplayChapter);FCLog(b);}

// ------------------------------------------------------------------------------------------------ sound
using FCSeStatFn=int(__cdecl*)(int);static int fcSeMute=-1;
static void FCSound(const char*name,bool hover=false){auto stat=(FCSeStatFn)0x447bd0;int&channel=*(int*)0x569628;int prev=channel,prevState=prev?stat(prev):0;
 if(hover&&prevState)return;
 if(fcSeMute<0){wchar_t f[MAX_PATH];swprintf_s(f,L"%s\\storymap-se-mute.flag",root);fcSeMute=GetEnvironmentVariableW(L"RECON_FLOW_PROBE",nullptr,0)>0||GetFileAttributesW(f)!=INVALID_FILE_ATTRIBUTES;}
 uintptr_t oldTask=*(uintptr_t*)0x56e1a4,oldVm=*(uintptr_t*)0x56e1a8;int oldMul=*(int*)0x47f798;
 int task[16]{},vm[16]{};Variable stack[8]{};char str[64]{};strcpy_s(str+12,52,name);task[2]=1;vm[4]=8;vm[9]=(int)stack;stack[0]={0,2,3,(int)str};
 *(uintptr_t*)0x56e1a4=(uintptr_t)task;*(uintptr_t*)0x56e1a8=(uintptr_t)vm;if(fcSeMute)*(int*)0x47f798=0;
 ((void(__cdecl*)(int))0x435290)(1);
 *(uintptr_t*)0x56e1a4=oldTask;*(uintptr_t*)0x56e1a8=oldVm;if(fcSeMute)*(int*)0x47f798=oldMul;
 if(logFile){fprintf(logFile,"inflow se %s setting=%d muted=%d prev=%d prev_state=%d handle=%d state=%d\n",name,*(int*)0x566a78,fcSeMute,prev,prevState,channel,channel?stat(channel):0);if(probe||perf||hitch)fflush(logFile);}}

// ------------------------------------------------------------------------------------------------ Hardware Direct2D 1.1 + DirectWrite Renderer
static View fcView{};static float fcK=1;
static int PX(float x){return fcView.x+int(floor(x*fcK+.5f));}static int PY(float y){return fcView.y+int(floor(y*fcK+.5f));}
static RECT PR(float x0,float y0,float x1,float y1){return {PX(x0),PY(y0),PX(x1),PY(y1)};}
static float LX(int x){return (x-fcView.x)/fcK;}static float LY(int y){return (y-fcView.y)/fcK;}
static const COLORREF FC_WHITE=RGB(238,234,228),FC_DIM=RGB(156,156,164),FC_UNREAD=RGB(192,190,198),FC_PROMPT=RGB(236,202,176),FC_NAME=RGB(226,192,142),FC_LINE=RGB(118,116,124),FC_LEAF=RGB(244,150,52);

static Microsoft::WRL::ComPtr<ID2D1Factory1> fcD2DFac;
static Microsoft::WRL::ComPtr<IDWriteFactory5> fcDWFac;
static Microsoft::WRL::ComPtr<IDWriteFontCollection1> fcDWFonts;
static Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> fcHrt;
static Microsoft::WRL::ComPtr<ID2D1DeviceContext> fcDctx;
static Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> fcBrush;
static Microsoft::WRL::ComPtr<ID2D1StrokeStyle> fcDashStyle;
static Microsoft::WRL::ComPtr<ID2D1PathGeometry> fcSwLeftGeo,fcSwRightGeo,fcSwAllGeo,fcChoiceGeo;
static std::unordered_map<std::wstring,Microsoft::WRL::ComPtr<ID2D1Bitmap>> fcBmpCache;
static std::unordered_map<std::wstring,Microsoft::WRL::ComPtr<ID2D1BitmapBrush>> fcTileCache;
static std::unordered_map<uint64_t,Microsoft::WRL::ComPtr<IDWriteTextFormat>> fcFmtCache;
struct FCLayEntry {Microsoft::WRL::ComPtr<IDWriteTextLayout> lay;float w=0,h=0;};
static std::unordered_map<std::wstring,FCLayEntry> fcLayCache;
static int fcHrtW=0,fcHrtH=0;

// Background pre-decoded raw premultiplied BGRA images (filled off-thread at title, zero lock contention!)
struct FCPreImg {UINT w=0,h=0;std::vector<BYTE> px;};
static SRWLOCK fcPreLock=SRWLOCK_INIT;
static std::unordered_map<std::wstring,FCPreImg> fcPreMap;

// Scene backdrop holder (keeps FCFree(fcSceneShot) compatible with backlog.inc!)
struct FCSceneHolder {
 std::vector<BYTE> bgra;int w=0,h=0;
 Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
};
static FCSceneHolder fcSceneShot;
static void FCFree(FCSceneHolder&s){s.bmp.Reset();s.bgra.clear();s.w=s.h=0;}

// GDI font kept ONLY for native Win32 EDIT control (fcSearch IME box)
static int fcFontsAdded=0;static std::unordered_map<int,HFONT> fcFonts;
static HFONT FCFont(bool serif,float px){
 if(!fcFontsAdded){fcFontsAdded=1;wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\font\\ReconquistaKRSerif.otf",root);AddFontResourceExW(p,FR_PRIVATE,nullptr);swprintf_s(p,L"%s\\font\\ReconquistaKR.otf",root);AddFontResourceExW(p,FR_PRIVATE,nullptr);}
 int h=std::max(6,int(px*fcK+.5f));int key=(serif?1<<20:0)|h;auto it=fcFonts.find(key);if(it!=fcFonts.end())return it->second;
 HFONT f=CreateFontW(-h,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,serif?L"Reconquista KR Serif 466b5524":L"Reconquista KR 466b5524");
 fcFonts[key]=f;return f;
}
static void FCClearFonts(){for(auto&f:fcFonts)DeleteObject(f.second);fcFonts.clear();}

static void FCAbandon(){
 (void)new auto(std::move(fcLayCache));fcLayCache.clear();
 (void)new auto(std::move(fcFmtCache));fcFmtCache.clear();
 (void)new auto(std::move(fcTileCache));fcTileCache.clear();
 (void)new auto(std::move(fcBmpCache));fcBmpCache.clear();
 fcSceneShot.bmp.Detach();fcSwLeftGeo.Detach();fcSwRightGeo.Detach();fcSwAllGeo.Detach();fcChoiceGeo.Detach();fcDashStyle.Detach();
 fcBrush.Detach();fcDctx.Detach();fcHrt.Detach();fcDWFonts.Detach();fcDWFac.Detach();fcD2DFac.Detach();
}

static bool FCD2DEnsureFactories(){
 if(fcD2DFac&&fcDWFac)return true;
 D2D1_FACTORY_OPTIONS o{};
 if(!fcD2DFac&&FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,__uuidof(ID2D1Factory1),&o,(void**)fcD2DFac.GetAddressOf())))return false;
 if(!fcDashStyle&&fcD2DFac){
  const float dashes[]={1.0f,2.5f};
  D2D1_STROKE_STYLE_PROPERTIES sp=D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT,D2D1_CAP_STYLE_FLAT,D2D1_CAP_STYLE_FLAT,D2D1_LINE_JOIN_MITER,10.f,D2D1_DASH_STYLE_CUSTOM,0.f);
  fcD2DFac->CreateStrokeStyle(sp,dashes,2,&fcDashStyle);
 }
 if(!fcDWFac&&FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory5),(IUnknown**)fcDWFac.GetAddressOf())))return false;
 if(!fcDWFonts){
  Microsoft::WRL::ComPtr<IDWriteFontSetBuilder1> sb;
  if(SUCCEEDED(fcDWFac->CreateFontSetBuilder(&sb))){
   for(auto n:{L"ReconquistaKR.otf",L"ReconquistaKRLarge.otf",L"ReconquistaKRSerif.otf",L"ReconquistaKRSerifLarge.otf"}){
    wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\font\\%s",root,n);
    Microsoft::WRL::ComPtr<IDWriteFontFile> ff;
    if(SUCCEEDED(fcDWFac->CreateFontFileReference(p,nullptr,&ff)))sb->AddFontFile(ff.Get());
   }
   Microsoft::WRL::ComPtr<IDWriteFontSet> set;
   if(SUCCEEDED(sb->CreateFontSet(&set)))fcDWFac->CreateFontCollectionFromFontSet(set.Get(),&fcDWFonts);
  }
 }
 return fcD2DFac!=nullptr&&fcDWFac!=nullptr;
}

static void FCD2DDropTarget(){
 fcBmpCache.clear();fcTileCache.clear();fcSceneShot.bmp.Reset();
 fcBrush.Reset();fcDctx.Reset();fcHrt.Reset();fcHrtW=fcHrtH=0;
}

static bool FCD2DEnsureTarget(){
 if(!fcWindow||!FCD2DEnsureFactories())return false;
 RECT r{};GetClientRect(fcWindow,&r);
 int w=std::max(1,int(r.right)),h=std::max(1,int(r.bottom));
 if(!fcHrt){
  bool gdiCompat=probe&&GetEnvironmentVariableW(L"RECON_FLOW_PROBE",nullptr,0)>0;
  HRESULT hr=fcD2DFac->CreateHwndRenderTarget(
   D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,gdiCompat?D2D1_ALPHA_MODE_IGNORE:D2D1_ALPHA_MODE_PREMULTIPLIED),96,96,gdiCompat?D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE:D2D1_RENDER_TARGET_USAGE_NONE),
   D2D1::HwndRenderTargetProperties(fcWindow,D2D1::SizeU(UINT32(w),UINT32(h)),D2D1_PRESENT_OPTIONS_IMMEDIATELY),&fcHrt);
  if(FAILED(hr))hr=fcD2DFac->CreateHwndRenderTarget(
   D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96),
   D2D1::HwndRenderTargetProperties(fcWindow,D2D1::SizeU(UINT32(w),UINT32(h)),D2D1_PRESENT_OPTIONS_IMMEDIATELY),&fcHrt);
  if(FAILED(hr))return false;
  fcHrt.As(&fcDctx);
  fcHrt->CreateSolidColorBrush(D2D1::ColorF(1,1,1),&fcBrush);
  fcHrtW=w;fcHrtH=h;
 }else if(w!=fcHrtW||h!=fcHrtH){
  if(SUCCEEDED(fcHrt->Resize(D2D1::SizeU(UINT32(w),UINT32(h))))){fcHrtW=w;fcHrtH=h;}
 }
 return fcHrt!=nullptr&&fcBrush!=nullptr;
}

static D2D1_COLOR_F FCCol(COLORREF c,float a=1.f){return D2D1::ColorF(GetRValue(c)/255.f,GetGValue(c)/255.f,GetBValue(c)/255.f,a);}

static bool FCDecodeToPBGRA(const std::wstring&name,FCPreImg&out){
 IWICImagingFactory* wf=ThreadWic();if(!wf)return false;
 wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\storymap\\%s",root,name.c_str());
 Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> fr;Microsoft::WRL::ComPtr<IWICFormatConverter> cv;
 UINT w=0,h=0;
 HRESULT hr=wf->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&dec);
 if(SUCCEEDED(hr))hr=dec->GetFrame(0,&fr);
 if(SUCCEEDED(hr))hr=fr->GetSize(&w,&h);
 if(FAILED(hr)||!w||!h||w>8192||h>8192)return false;
 hr=wf->CreateFormatConverter(&cv);
 if(SUCCEEDED(hr))hr=cv->Initialize(fr.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
 if(FAILED(hr))return false;
 out.px.resize(size_t(w)*h*4);
 hr=cv->CopyPixels(nullptr,w*4,UINT(out.px.size()),out.px.data());
 if(FAILED(hr)){out.px.clear();return false;}
 out.w=w;out.h=h;return true;
}

static ID2D1Bitmap* FCBmp(const std::wstring&name){
 if(!fcHrt)return nullptr;
 auto it=fcBmpCache.find(name);
 if(it!=fcBmpCache.end())return it->second.Get();
 FCPreImg img;bool got=false;
 {
  AcquireSRWLockShared(&fcPreLock);
  auto pit=fcPreMap.find(name);
  if(pit!=fcPreMap.end()&&pit->second.w&&pit->second.h&&!pit->second.px.empty()){img=pit->second;got=true;}
  ReleaseSRWLockShared(&fcPreLock);
 }
 if(!got)got=FCDecodeToPBGRA(name,img);
 Microsoft::WRL::ComPtr<ID2D1Bitmap> bm;
 if(got){
  auto bp=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
  fcHrt->CreateBitmap(D2D1::SizeU(img.w,img.h),img.px.data(),img.w*4,bp,&bm);
 }
 fcBmpCache[name]=bm;
 return bm.Get();
}

static ID2D1BitmapBrush* FCTileBrush(const std::wstring&name,int sx,int sy,int sw,int sh){
 if(!fcHrt)return nullptr;
 wchar_t key[256];swprintf_s(key,L"%s|%d,%d,%d,%d",name.c_str(),sx,sy,sw,sh);
 auto it=fcTileCache.find(key);if(it!=fcTileCache.end())return it->second.Get();
 ID2D1Bitmap* src=FCBmp(name);
 Microsoft::WRL::ComPtr<ID2D1BitmapBrush> br;
 if(src){
  auto sz=src->GetPixelSize();
  if(sx>=0&&sy>=0&&sw>0&&sh>0&&UINT(sx+sw)<=sz.width&&UINT(sy+sh)<=sz.height){
   Microsoft::WRL::ComPtr<ID2D1Bitmap> sub;
   auto bp=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
   if(SUCCEEDED(fcHrt->CreateBitmap(D2D1::SizeU(UINT32(sw),UINT32(sh)),nullptr,0,bp,&sub))){
    D2D1_POINT_2U dstPt{0,0};D2D1_RECT_U srcRc{UINT32(sx),UINT32(sy),UINT32(sx+sw),UINT32(sy+sh)};
    if(SUCCEEDED(sub->CopyFromBitmap(&dstPt,src,&srcRc))){
     D2D1_BITMAP_BRUSH_PROPERTIES bbp{D2D1_EXTEND_MODE_WRAP,D2D1_EXTEND_MODE_WRAP,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR};
     fcHrt->CreateBitmapBrush(sub.Get(),bbp,&br);
    }
   }
  }
 }
 fcTileCache[key]=br;
 return br.Get();
}

static IDWriteTextFormat* FCFmt(bool serif,float px,int anchor,bool wrap,bool ellipsis,bool systemBold=false){
 if(!FCD2DEnsureFactories())return nullptr;
 int px10=int(px*10.f+.5f);
 uint64_t key=(uint64_t(px10)<<12)|(uint64_t(serif?1:0)<<8)|(uint64_t(anchor&3)<<4)|(uint64_t(wrap?1:0)<<2)|(uint64_t(ellipsis?1:0)<<1)|uint64_t(systemBold?1:0);
 auto it=fcFmtCache.find(key);if(it!=fcFmtCache.end())return it->second.Get();
 Microsoft::WRL::ComPtr<IDWriteTextFormat> f;
 const wchar_t* fam=systemBold?L"Malgun Gothic":(serif?L"Reconquista KR Serif 466b5524":L"Reconquista KR 466b5524");
 fcDWFac->CreateTextFormat(fam,systemBold?nullptr:fcDWFonts.Get(),systemBold?DWRITE_FONT_WEIGHT_BOLD:DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,px,L"ko-kr",&f);
 if(f){
  f->SetTextAlignment(anchor==1?DWRITE_TEXT_ALIGNMENT_CENTER:anchor==2?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING);
  f->SetWordWrapping(wrap?DWRITE_WORD_WRAPPING_WRAP:DWRITE_WORD_WRAPPING_NO_WRAP);
  if(ellipsis){
   DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
   Microsoft::WRL::ComPtr<IDWriteInlineObject> el;
   if(SUCCEEDED(fcDWFac->CreateEllipsisTrimmingSign(f.Get(),&el)))f->SetTrimming(&tr,el.Get());
  }
 }
 fcFmtCache[key]=f;
 return f.Get();
}

static const FCLayEntry* FCLayoutText(const std::wstring&t,IDWriteTextFormat*f,float maxW,float maxH){
 if(!f||!fcDWFac)return nullptr;
 std::wstring k;k.reserve(t.size()+32);k=t;k.push_back(L'\x1f');
 wchar_t suf[48];swprintf_s(suf,L"%Ix|%d|%d",uintptr_t(f),int(maxW*4.f+.5f),int(maxH*4.f+.5f));k+=suf;
 auto it=fcLayCache.find(k);if(it!=fcLayCache.end())return it->second.lay?&it->second:nullptr;
 FCLayEntry e;
 if(SUCCEEDED(fcDWFac->CreateTextLayout(t.c_str(),UINT32(t.size()),f,maxW,maxH,&e.lay))&&e.lay){
  DWRITE_TEXT_METRICS m{};if(SUCCEEDED(e.lay->GetMetrics(&m))){e.w=m.widthIncludingTrailingWhitespace;e.h=m.height;}
 }
 if(fcLayCache.size()>10000)fcLayCache.clear();
 auto res=fcLayCache.emplace(std::move(k),std::move(e));
 return res.first->second.lay?&res.first->second:nullptr;
}

// Logical-coordinate D2D drawing primitives (active during FCD2DRender)
static ID2D1RenderTarget* fcRT=nullptr;
static ID2D1DeviceContext* fcRTctx=nullptr;

static void D2DFill(float x0,float y0,float x1,float y1,COLORREF c,float a=1.f){
 if(!fcRT||x1<=x0||y1<=y0)return;
 fcBrush->SetColor(FCCol(c,a));fcRT->FillRectangle(D2D1::RectF(x0,y0,x1,y1),fcBrush.Get());
}
static void D2DDim(float x0,float y0,float x1,float y1,BYTE alpha){
 D2DFill(x0,y0,x1,y1,RGB(0,0,0),alpha/255.f);
}
static void D2DFrameRect(float x0,float y0,float x1,float y1,COLORREF c,float stroke=0.6f){
 if(!fcRT||x1<=x0||y1<=y0)return;
 fcBrush->SetColor(FCCol(c));float h=stroke*.5f;
 fcRT->DrawRectangle(D2D1::RectF(x0+h,y0+h,x1-h,y1-h),fcBrush.Get(),stroke);
}
static void D2DPic(ID2D1Bitmap*bm,float x,float y,float w,float h,float opacity=1.f,const D2D1_RECT_F*src=nullptr){
 if(!fcRT||!bm||w<=0||h<=0)return;
 D2D1_RECT_F d=D2D1::RectF(x,y,x+w,y+h);
 fcRT->DrawBitmap(bm,d,opacity,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,src);
}
static void D2DPlate(const std::wstring&name,float x,float y,float w,float h,float capFrac){
 ID2D1Bitmap*bm=FCBmp(name);if(!bm||w<=0||h<=0)return;
 auto sz=bm->GetSize();float cap=std::max(1.f,sz.width*capFrac),dcap=std::max(1.f,cap*h/sz.height);
 if(dcap*2.f>=w)dcap=w/3.f;
 D2D1_RECT_F sl{0,0,cap,sz.height},sm{cap,0,sz.width-cap,sz.height},sr{sz.width-cap,0,sz.width,sz.height};
 D2DPic(bm,x,y,dcap,h,1.f,&sl);
 D2DPic(bm,x+dcap,y,w-2.f*dcap,h,1.f,&sm);
 D2DPic(bm,x+w-dcap,y,dcap,h,1.f,&sr);
}
static void D2DTile(const std::wstring&name,int sx,int sy,int sw,int sh,float x0,float y0,float x1,float y1,BYTE alpha=255){
 if(!fcRT||x1<=x0||y1<=y0)return;
 ID2D1BitmapBrush*br=FCTileBrush(name,sx,sy,sw,sh);if(!br)return;
 br->SetOpacity(alpha/255.f);
 br->SetTransform(D2D1::Matrix3x2F::Scale(0.25f,0.25f)*D2D1::Matrix3x2F::Translation(x0,y0));
 fcRT->FillRectangle(D2D1::RectF(x0,y0,x1,y1),br);
}

static float FCTextW(const std::wstring&t,bool serif,float px){
 if(t.empty())return 0;
 IDWriteTextFormat*f=FCFmt(serif,px,0,false,false);
 auto*e=FCLayoutText(t,f,4000.f,200.f);return e?e->w:0.f;
}
static int FCWrapHeight(const std::wstring&t,float w,float px){
 IDWriteTextFormat*f=FCFmt(false,px,0,true,false);
 auto*e=FCLayoutText(t,f,std::max(8.f,w),10000.f);
 float h=e?e->h:(px*1.3f);
 return std::max(1,int(ceilf(h*fcK)));
}
static float D2DText(const std::wstring&t,float x,float y,bool serif,float px,COLORREF color,int anchor=0,bool shadow=true,float maxw=0){
 if(!fcRT||t.empty())return 0;
 bool ell=maxw>0;
 IDWriteTextFormat*f=FCFmt(serif,px,0,false,ell);
 auto*e=FCLayoutText(t,f,ell?maxw:4000.f,200.f);if(!e)return 0;
 float w=ell?std::min(maxw,e->w):e->w;
 float X=x,Y=y-e->h*.5f;
 if(anchor==1)X-=w*.5f;else if(anchor==2)X-=w;
 if(shadow){fcBrush->SetColor(D2D1::ColorF(0,0,0,1));fcRT->DrawTextLayout(D2D1::Point2F(X+0.9f,Y+0.9f),e->lay.Get(),fcBrush.Get(),ell?D2D1_DRAW_TEXT_OPTIONS_CLIP:D2D1_DRAW_TEXT_OPTIONS_NONE);}
 fcBrush->SetColor(FCCol(color));fcRT->DrawTextLayout(D2D1::Point2F(X,Y),e->lay.Get(),fcBrush.Get(),ell?D2D1_DRAW_TEXT_OPTIONS_CLIP:D2D1_DRAW_TEXT_OPTIONS_NONE);
 return e->w;
}
static void D2DWrap(const std::wstring&t,float x,float y,float w,float px,COLORREF color,int maxLines=0){
 if(!fcRT||t.empty())return;
 IDWriteTextFormat*f=FCFmt(false,px,0,true,maxLines>0);
 float h=maxLines>0?(px*1.32f*float(maxLines)):10000.f;
 // Review fix (A6): px*1.32 per line is shorter than the font's own line (about 1.45 em for the game font), so DirectWrite
 // trimmed a two-line scene summary to one line with an ellipsis. Size the box from one real line, as the GDI version
 // did with tmHeight. RECON_OFF=cardlines keeps the 1.32 box.
 if(maxLines>0&&!Off(OFF_CARDLINES)){auto*one=FCLayoutText(L"\xAC00",f,4000.f,200.f);if(one&&one->h>0)h=one->h*float(maxLines)+0.5f;}
 auto*e=FCLayoutText(t,f,std::max(8.f,w),h);if(!e)return;
 D2D1_DRAW_TEXT_OPTIONS opt=maxLines>0?D2D1_DRAW_TEXT_OPTIONS_CLIP:D2D1_DRAW_TEXT_OPTIONS_NONE;
 fcBrush->SetColor(D2D1::ColorF(0,0,0,1));fcRT->DrawTextLayout(D2D1::Point2F(x+0.9f,y+0.9f),e->lay.Get(),fcBrush.Get(),opt);
 fcBrush->SetColor(FCCol(color));fcRT->DrawTextLayout(D2D1::Point2F(x,y),e->lay.Get(),fcBrush.Get(),opt);
}
static void D2DChoiceIcon(float x,float y,int count){
 if(!fcRT||!fcD2DFac)return;
 if(!fcChoiceGeo){
  Microsoft::WRL::ComPtr<ID2D1GeometrySink> k;float w=12,h=5;
  if(SUCCEEDED(fcD2DFac->CreatePathGeometry(&fcChoiceGeo))&&SUCCEEDED(fcChoiceGeo->Open(&k))){
   k->BeginFigure(D2D1::Point2F(0,h/2),D2D1_FIGURE_BEGIN_FILLED);
   k->AddLine(D2D1::Point2F(2.5f,0));k->AddLine(D2D1::Point2F(w-2.5f,0));
   k->AddLine(D2D1::Point2F(w,h/2));k->AddLine(D2D1::Point2F(w-2.5f,h));k->AddLine(D2D1::Point2F(2.5f,h));
   k->EndFigure(D2D1_FIGURE_END_CLOSED);k->Close();
  }
 }
 if(fcChoiceGeo){
  D2D1_MATRIX_3X2_F base;fcRT->GetTransform(&base);
  fcRT->SetTransform(D2D1::Matrix3x2F::Translation(x,y)*base);
  fcBrush->SetColor(FCCol(RGB(150,22,44)));fcRT->FillGeometry(fcChoiceGeo.Get(),fcBrush.Get());
  fcBrush->SetColor(FCCol(RGB(214,206,206)));fcRT->DrawGeometry(fcChoiceGeo.Get(),fcBrush.Get(),0.6f);
  fcRT->SetTransform(base);
 }
 if(count>1)D2DText(std::to_wstring(count),x+14.5f,y+2.5f,false,9,RGB(226,200,200),0,false);
}
static void D2DViewIcon(float x,float y,int count){
 if(!fcRT)return;
 float r=5;D2D1_ELLIPSE el=D2D1::Ellipse(D2D1::Point2F(x+r,y+0.6f*r),r,0.6f*r);
 fcRT->PushAxisAlignedClip(D2D1::RectF(x-1,y-1,x+2*r+1,y+0.6f*r),D2D1_ANTIALIAS_MODE_ALIASED);
 // review fix (A4): the old GDI Arc (counter-clockwise) put purple on the upper half and red on the lower one
 const COLORREF upper=Off(OFF_ICONCOLOR)?RGB(222,40,70):RGB(110,60,230),lower=Off(OFF_ICONCOLOR)?RGB(110,60,230):RGB(222,40,70);
 fcBrush->SetColor(FCCol(upper));fcRT->DrawEllipse(el,fcBrush.Get(),1.4f);
 fcRT->PopAxisAlignedClip();
 fcRT->PushAxisAlignedClip(D2D1::RectF(x-1,y+0.6f*r,x+2*r+1,y+1.2f*r+1),D2D1_ANTIALIAS_MODE_ALIASED);
 fcBrush->SetColor(FCCol(lower));fcRT->DrawEllipse(el,fcBrush.Get(),1.4f);
 fcRT->PopAxisAlignedClip();
 if(count>1)D2DText(std::to_wstring(count),x+2*r+2.5f,y+.6f*r,false,9,RGB(200,196,214),0,false);
}
static void D2DLeaf(float x,float y,float size){
 ID2D1Bitmap*bm=FCBmp(L"leaf.png");if(!bm)return;
 auto sz=bm->GetSize();D2DPic(bm,x,y,size,size*sz.height/std::max(1.f,sz.width));
}
static void D2DCheck(float x,float y,COLORREF c){
 D2DText(L"✓",x,y,false,11,c,0,false);D2DText(L"✓",x+.35f,y,false,11,c,0,false);
}

// ------------------------------------------------------------------------------------------------ state
static int fcPage=0,fcCursor=-1,fcHover=-1,fcHotPlate=-1;static bool fcHelp=false;
static int fcScope=-1,fcSceneSel=0,fcSceneTop=0,fcItemSel=0,fcLineTop=0;static std::wstring fcQuery,fcQueryLower;static bool fcSearchShown=false;
struct FCItem {int kind,node,top,height;};
static std::vector<int> fcSceneList,fcSceneHits;static std::vector<FCItem> fcItems;static int fcItemsHeight=0;
static int ChapterPages(int c){return fcChapters[c].pages;}
static int ReadPages(int c){return fcChapters[c].readPages;}
static int ScenePagesRead(int s){return fcScenes[s].readPages;}
static bool FCOpenAll(){return reviewEnabled;}
static bool FCNodeSeen(int n){return FCOpenAll()||FCIsRead(n);}
static bool FCSceneSeen(int s){return FCOpenAll()||fcScenes[s].readAny>0;}
static bool FCChapterSeen(int c){return FCOpenAll()||fcChapters[c].readAny>0;}
static bool FCPageSeen(int p){for(int c=0;c<int(fcChapters.size());c++)if(fcChapters[c].page==p&&FCChapterSeen(c))return true;return false;}
static bool FCLaneSeen(const FCDeco&d){float l0=std::min(d.x0,d.x1-1)-7,l1=std::max(d.x1,d.x0+1)+7;if(d.kind==6){float cx=(d.x0+d.x1)/2;l0=cx-90;l1=cx+90;for(auto&h:fcDecos)if(h.page==d.page&&(h.kind==3||h.kind==4)&&h.x0<=cx&&cx<=h.x1){l0=h.x0-7;l1=h.x1+7;}}
 for(int c=0;c<int(fcChapters.size());c++){auto&ch=fcChapters[c];if(ch.page==d.page&&ch.x0>=l0&&ch.x1<=l1&&FCChapterSeen(c))return true;}return false;}
static bool FCBlockSeen(int head){if(FCNodeSeen(head))return true;auto it=fcOptions.find(head);if(it!=fcOptions.end())for(int j:it->second)if(FCNodeSeen(j))return true;return false;}
static bool FCNodeShown(int n){auto&x=fcNodes[n];if((x.kind==2||x.kind==4)&&x.owner>=0)return FCBlockSeen(x.owner);if(x.kind==1||x.kind==3)return FCBlockSeen(n);return FCNodeSeen(n);}
static void FCNotYet(){FCSound("cancel");fcStatus=L"아직 읽지 않은 곳입니다.";InvalidateRect(fcWindow,nullptr,FALSE);FCLog("not_yet");}
static const wchar_t* Weekday(int d){static const wchar_t* w[]={L"수",L"목",L"금",L"토",L"일",L"월",L"화"};return d>0?w[(d-1)%7]:L"";}
static std::wstring Num(int v){auto s=std::to_wstring(v);for(int i=int(s.size())-3;i>0;i-=3)s.insert(size_t(i),L",");return s;}
static std::wstring DayText(int d){if(d<=0||d>19)return L"";return std::to_wstring(d)+L"일째 ("+Weekday(d)+L")";}
static void FCUpdateQueryLower(){fcQueryLower.resize(fcQuery.size());for(size_t i=0;i<fcQuery.size();i++)fcQueryLower[i]=(wchar_t)towlower(fcQuery[i]);if(!fcQueryLower.empty())FCBuildSearchKeys();}
static bool Matches(const FCNode&n){if(fcQueryLower.empty())return true;return n.searchKey.find(fcQueryLower)!=std::wstring::npos;}
static bool NodeHit(int i){auto&n=fcNodes[i];return (n.kind==0||n.kind==2)&&FCNodeShown(i)&&Matches(n);}

// ------------------------------------------------------------------------------------------------ map page
static bool InCell(const FCChapter&c,float x,float y){return x>=c.x0&&x<c.x1&&y>=c.y0&&y<c.y1;}
static int MapHit(int px,int py){float x=LX(px),y=LY(py);for(int i=0;i<int(fcChapters.size());i++)if(fcChapters[i].page==fcPage&&InCell(fcChapters[i],x,y)&&FCChapterSeen(i))return i;return -1;}
static bool fcFromChronicle=false;
static bool FCChronicleReachable(){Variable*sel=VarOf(0x405ba90fu);return sel&&(sel->value==0||fcFromChronicle);}
static const float FSX=88,FSY=30,FSW=74,FSH=24,FSSPLIT=FSX+FSW/2;
static const RECT* PlateRects(){static RECT r[5]={{398,14,494,56},{496,10,658,31},{496,38,658,59},{658,23,728,47},{125,30,162,54}};return r;}
static int PlateHit(int px,int py){float x=LX(px),y=LY(py);auto r=PlateRects();for(int i=0;i<5;i++)if(x>=r[i].left&&x<r[i].right&&y>=r[i].top&&y<r[i].bottom)return i;return -1;}

static void DrawCell(int i){
 auto&c=fcChapters[i];D2DFill(c.x0,c.y0,c.x1,c.y1,RGB(0,0,0));
 int read=ReadPages(i),pages=ChapterPages(i);bool done=pages>0&&read==pages,touched=read>0;
 if(i==fcCursor){D2DTile(L"plate_crimson.png",40,30,444,112,c.x0+.5f,c.y0+.5f,c.x1-.5f,c.y1-.5f);D2DFrameRect(c.x0+.5f,c.y0+.5f,c.x1-.5f,c.y1-.5f,RGB(206,200,200),0.8f);}
 else if(i==fcHover){D2DFrameRect(c.x0+.5f,c.y0+.5f,c.x1-.5f,c.y1-.5f,RGB(176,170,176),0.6f);}
 float mid=(c.y0+c.y1)/2,tx=c.x0+7;
 if(done){D2DCheck(tx,mid,FC_WHITE);tx+=12;}
 float size=(c.x1-c.x0)>60?13.f:12.f;
 tx+=D2DText(c.cell,tx,mid,true,size,(touched||i==fcCursor)?FC_WHITE:FC_UNREAD,0,true,c.x1-tx-6)+6;
 if(!c.extra.empty())tx+=D2DText(c.extra,tx,mid+.5f,false,10,RGB(170,168,178),0,false)+6;
 float rx=c.x1-6;
 if(c.views){rx-=13+(c.views>1?6:0);D2DViewIcon(rx,mid-3.2f,c.views);rx-=4;}
 if(c.choices){rx-=12+(c.choices>1?2.5f+FCTextW(std::to_wstring(c.choices),false,9):0);D2DChoiceIcon(rx,mid-2.5f,c.choices);rx-=4;}
 if(fcHere>=0&&fcNodes[fcHere].chapter==i){D2DLeaf(rx-17,mid-8,15);D2DText(L"지금",rx-19,mid,false,10,FC_LEAF,2);}
 D2DFrameRect(c.x0,c.y0,c.x1,c.y1,FC_LINE,0.6f);
}

static Microsoft::WRL::ComPtr<ID2D1PathGeometry> FCPoly(std::initializer_list<D2D1_POINT_2F> pts){
 Microsoft::WRL::ComPtr<ID2D1PathGeometry> g;Microsoft::WRL::ComPtr<ID2D1GeometrySink> k;
 if(!fcD2DFac||FAILED(fcD2DFac->CreatePathGeometry(&g))||FAILED(g->Open(&k)))return nullptr;
 auto it=pts.begin();k->BeginFigure(*it,D2D1_FIGURE_BEGIN_FILLED);for(++it;it!=pts.end();++it)k->AddLine(*it);k->EndFigure(D2D1_FIGURE_END_CLOSED);
 return SUCCEEDED(k->Close())?g:nullptr;
}
static void DrawFlowSwitch(){
 float c=FSH/5,x0=FSX,x1=FSX+FSW,y0=FSY,y1=FSY+FSH,ym=FSY+FSH/2;bool can=FCChronicleReachable(),over=can&&fcHotPlate==4;
 if(!fcSwAllGeo){
  fcSwAllGeo=FCPoly({{x0+c,y0},{x1-c,y0},{x1,ym},{x1-c,y1},{x0+c,y1},{x0,ym}});
  fcSwLeftGeo=FCPoly({{x0+c,y0},{FSSPLIT,y0},{FSSPLIT,y1},{x0+c,y1},{x0,ym}});
  fcSwRightGeo=FCPoly({{FSSPLIT,y0},{x1-c,y0},{x1,ym},{x1-c,y1},{FSSPLIT,y1}});
 }
 if(!fcSwAllGeo||!fcSwLeftGeo||!fcSwRightGeo)return;
 fcBrush->SetColor(FCCol(RGB(150,52,72)));fcRT->FillGeometry(fcSwLeftGeo.Get(),fcBrush.Get());
 fcBrush->SetColor(FCCol(over?RGB(86,34,46):RGB(44,18,26)));fcRT->FillGeometry(fcSwRightGeo.Get(),fcBrush.Get());
 fcBrush->SetColor(FCCol(RGB(185,128,135)));fcRT->DrawGeometry(fcSwAllGeo.Get(),fcBrush.Get(),0.85f);
 fcRT->DrawLine(D2D1::Point2F(FSSPLIT,y0),D2D1::Point2F(FSSPLIT,y1),fcBrush.Get(),0.85f);
 IDWriteTextFormat*mf=FCFmt(false,12.f,1,false,false,true);
 if(mf){
  mf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  if(auto*e=FCLayoutText(FLOW_WORD,mf,FSSPLIT-x0,FSH)){fcBrush->SetColor(FCCol(RGB(255,240,228)));fcRT->DrawTextLayout(D2D1::Point2F(x0,y0),e->lay.Get(),fcBrush.Get());}
  if(auto*e=FCLayoutText(L"연표",mf,x1-FSSPLIT,FSH)){fcBrush->SetColor(FCCol(!can?RGB(92,72,76):over?RGB(255,240,228):RGB(150,118,118)));fcRT->DrawTextLayout(D2D1::Point2F(FSSPLIT,y0),e->lay.Get(),fcBrush.Get());}
 }
}

static void DrawMap(int page){
 D2DPic(FCBmp(L"frame.png"),0,0,800,600);
 D2DText(L"이야기 흐름",225,44,true,21,FC_WHITE,1);
 static const wchar_t* plates[4]={nullptr,L"대사 찾기",L"지금 자리로",L"닫기"};float px[4]={445,576,576,693},py[4]={35,20.5f,48.5f,35},ps[4]={14,12,12,13};
 for(int k=0;k<4;k++){std::wstring t=k?plates[k]:(page?L"본편으로":L"최종편으로");if(k==2&&fcReplay)t=L"다시보기 끝내기";bool shut=k==0&&!FCPageSeen(1-page);D2DText(t,px[k],py[k],true,ps[k],shut?RGB(120,112,114):k==fcHotPlate?RGB(255,236,200):FC_WHITE,1);}
 DrawFlowSwitch();
 D2DText(L"갈래",70,79,true,11,FC_WHITE,1);D2DText(L"날짜",46,105,true,11,FC_WHITE,1);
 for(auto&d:fcDecos)if(d.page==page&&d.kind==0)D2DFill(d.x0,d.y0,d.x1,d.y1,FC_LINE);
  else if(d.page==page&&d.kind==6&&FCLaneSeen(d)){float cx=(d.x0+d.x1)/2;fcBrush->SetColor(FCCol(d.color));fcRT->DrawLine(D2D1::Point2F(cx,d.y0+1),D2D1::Point2F(cx,d.y1),fcBrush.Get(),1.0f,fcDashStyle.Get());}
 for(int i=0;i<int(fcChapters.size());i++)if(fcChapters[i].page==page&&FCChapterSeen(i))DrawCell(i);
 for(auto&d:fcDecos){if(d.page!=page)continue;float mid=(d.y0+d.y1)/2;
  if(d.kind==1||d.kind==2){
   const std::wstring sn=d.kind==1?L"stone_navy.png":L"stone_gray.png";
   if(ID2D1Bitmap*sb=FCBmp(sn)){auto sz=sb->GetPixelSize();D2DTile(sn,0,0,int(sz.width),int(sz.height),d.x0,d.y0,d.x1,d.y1);}
   D2DFrameRect(d.x0,d.y0,d.x1,d.y1,RGB(40,36,58),0.6f);
   D2DText(d.main,d.x0+7,mid,true,12,FC_WHITE);if(!d.sub.empty())D2DText(d.sub,d.x1-5,mid,false,10,d.color,2);
  }
  else if(d.kind==3||d.kind==4){D2DPlate(d.kind==3?L"plate_crimson.png":L"plate_navy.png",d.x0,d.y0,d.x1-d.x0,d.y1-d.y0,.07f);D2DText(FCLaneSeen(d)?d.main:L"?",(d.x0+d.x1)/2,mid,true,15,FC_WHITE,1);}
  else if(d.kind==5)D2DText(d.main,(d.x0+d.x1)/2,mid,false,10,RGB(176,174,184),1,false);}
 // info strip
 D2DFill(94,542,760,562,RGB(0,0,0));D2DFill(94,542,760,542.5f,FC_LINE);std::wstring info;int c=fcHover>=0?fcHover:fcCursor;
 if(c>=0&&!FCChapterSeen(c))info=L"아직 읽은 장이 없습니다.";else if(c>=0){auto&ch=fcChapters[c];info=ch.title;auto day=DayText(ch.day);if(!day.empty())info+=L"  ·  "+day;info+=L"  ·  장면 "+std::to_wstring(ch.scenes)+L"  ·  대사 "+Num(ch.pages)+L"줄";info+=ch.choices?L"  ·  선택지 "+std::to_wstring(ch.choices):L"  ·  선택지 없음";int rd=ReadPages(c);if(rd)info+=rd==ch.pages?L"  ·  다 읽음":L"  ·  읽음 "+Num(rd)+L"/"+Num(ch.pages)+L"줄";}
 if(!fcStatus.empty())info=fcStatus;D2DText(info,101,552,false,11,RGB(222,220,228),0,true,520);D2DText(page?L"F1 도움말 · Tab 본편 · Enter 열기 · Esc 닫기":L"F1 도움말 · Tab 최종편 · Enter 열기 · Esc 닫기",753,552,false,10,RGB(150,150,160),2,false);
}

// ------------------------------------------------------------------------------------------------ chapter page
static const float LX0=262,LX1=764,LTOP=121,LBOT=516,SX0=20,SX1=252,STOP=110,SCARD=52,SSTEP=56;
static void Rebuild(){
 FCUpdateQueryLower();
 fcSceneList.clear();fcSceneHits.clear();
 int a=0,z=int(fcScenes.size());if(fcScope>=0){a=fcChapters[fcScope].scene0;z=a+fcChapters[fcScope].scenes;}
 for(int s=a;s<z;s++){if(!FCSceneSeen(s))continue;int hits=0;auto&sc=fcScenes[s];if(!fcQueryLower.empty()){for(int i=sc.first;i<sc.first+sc.count;i++)if(NodeHit(i))hits++;if(!hits)continue;}fcSceneList.push_back(s);fcSceneHits.push_back(hits);}
 fcSceneSel=std::clamp(fcSceneSel,0,std::max(0,int(fcSceneList.size())-1));fcItems.clear();fcItemsHeight=0;if(fcSceneList.empty())return;auto&sc=fcScenes[fcSceneList[fcSceneSel]];
 float tw=LX1-(LX0+22)-30;int y=0;auto add=[&](int kind,int node,int h){fcItems.push_back({kind,node,y,h});y+=h;};
 std::vector<int> blocks;
 auto block=[&](int head){if(std::find(blocks.begin(),blocks.end(),head)!=blocks.end()||!FCBlockSeen(head))return;auto it=fcOptions.find(head);std::vector<int> opts=it==fcOptions.end()?std::vector<int>{}:it->second;bool hit=fcQueryLower.empty();for(int j:opts)hit=hit||Matches(fcNodes[j]);if(!hit)return;blocks.push_back(head);bool view=fcNodes[head].kind==3;add(view?3:1,head,int(17*fcK));for(int j:opts)add(view?4:2,j,int(30*fcK));add(-1,-1,int(6*fcK));};
 for(int i=sc.first;i<sc.first+sc.count;i++){auto&n=fcNodes[i];
  if(n.kind==0){if(!FCNodeSeen(i)||!Matches(n))continue;int h=FCWrapHeight(n.text.empty()?L"…":n.text,tw,12)+int(((n.speaker.empty()?0:15)+9)*fcK);add(0,i,h+int(fcK));}
  else if(n.kind==1||n.kind==3)block(i);
  else if(n.kind==2&&n.owner>=0){if(fcNodes[n.owner].scene!=n.scene)block(n.owner);}
  else if(n.kind==2&&FCNodeSeen(i)&&Matches(n))add(5,i,int(24*fcK));}
 fcItemsHeight=y;fcItemSel=std::clamp(fcItemSel,0,std::max(0,int(fcItems.size())-1));while(fcItemSel<int(fcItems.size())-1&&(fcItems[fcItemSel].kind<0||fcItems[fcItemSel].kind==1||fcItems[fcItemSel].kind==3))fcItemSel++;
}
static int SelectableStep(int from,int d){int i=from;for(int g=0;g<int(fcItems.size());g++){i+=d;if(i<0||i>=int(fcItems.size()))return from;if(fcItems[i].kind==0||fcItems[i].kind==2||fcItems[i].kind==4||fcItems[i].kind==5)return i;}return from;}
static void EnsureItemVisible(){if(fcItems.empty())return;int top=fcItems[fcItemSel].top,bot=top+fcItems[fcItemSel].height,view=int((LBOT-LTOP)*fcK);if(top<fcLineTop)fcLineTop=top;if(bot>fcLineTop+view)fcLineTop=bot-view;fcLineTop=std::clamp(fcLineTop,0,std::max(0,fcItemsHeight-view));}
static void EnsureSceneVisible(){int rows=int((560-STOP)/SSTEP);if(fcSceneSel<fcSceneTop)fcSceneTop=fcSceneSel;if(fcSceneSel>=fcSceneTop+rows)fcSceneTop=fcSceneSel-rows+1;fcSceneTop=std::clamp(fcSceneTop,0,std::max(0,int(fcSceneList.size())-rows));}

// Fast GPU-downscaled scene capture (~0.4 ms instead of 70 ms GDI StretchDIBits!)
static void CaptureScene(){
 SettleAll();FCFree(fcSceneShot);
 Bitmap*b=*(Bitmap**)0x56a6a8;if(!Valid(b)||fcView.w<=0||fcView.h<=0)return;
 int cw=std::min(fcView.w,1600),ch=std::min(fcView.h,1200);
 auto it=shadows.find(b);
 if(gpuOn&&it!=shadows.end()&&it->second->gMain.Valid()){
  if(GpuReadbackScaledBGRA(it->second->gMain,cw,ch,fcSceneShot.bgra)){fcSceneShot.w=cw;fcSceneShot.h=ch;return;}
 }
 // CPU fallback (fast 1x -> BGRA)
 fcSceneShot.w=b->w;fcSceneShot.h=b->h;fcSceneShot.bgra.resize(size_t(b->w)*b->h*4);
 for(int y=0;y<b->h;y++)PackBGR24toBGRA32(fcSceneShot.bgra.data()+size_t(y)*b->w*4,b->pixels+size_t(y)*b->pitch,b->w);
}

static ID2D1Bitmap* FCSceneBitmap(){
 if(!fcHrt||fcSceneShot.bgra.empty()||fcSceneShot.w<=0||fcSceneShot.h<=0)return nullptr;
 if(!fcSceneShot.bmp){
  auto bp=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
  fcHrt->CreateBitmap(D2D1::SizeU(UINT32(fcSceneShot.w),UINT32(fcSceneShot.h)),fcSceneShot.bgra.data(),UINT32(fcSceneShot.w*4),bp,&fcSceneShot.bmp);
 }
 return fcSceneShot.bmp.Get();
}

static void OpenChapter(int c,int focusNode){if(!FCChapterSeen(c)){FCNotYet();return;}FCSound("push");fcPage=2;fcScope=c;fcQuery.clear();if(fcSearch)SetWindowTextW(fcSearch,L"");fcSearchShown=false;fcSceneSel=0;fcSceneTop=0;fcItemSel=0;fcLineTop=0;Rebuild();
 if(focusNode>=0){for(int k=0;k<int(fcSceneList.size());k++)if(fcSceneList[k]==fcNodes[focusNode].scene)fcSceneSel=k;Rebuild();for(int k=0;k<int(fcItems.size());k++)if(fcItems[k].node==focusNode)fcItemSel=k;
  if(!fcItems.empty()){int k=fcItems[fcItemSel].kind;if(!(k==0||k==2||k==4||k==5)){int f=SelectableStep(fcItemSel,1);fcItemSel=f!=fcItemSel?f:SelectableStep(fcItemSel,-1);}}}
 EnsureSceneVisible();EnsureItemVisible();char b[100];sprintf_s(b,"page=2 chapter=%d scene=%d item=%d",c,fcSceneList.empty()?-1:fcSceneList[fcSceneSel],fcItemSel);FCLog(b);}
static void OpenSearchAll(){FCSound("push");fcPage=2;fcScope=-1;fcQuery.clear();if(fcSearch)SetWindowTextW(fcSearch,L"");fcSceneSel=0;fcSceneTop=0;fcItemSel=0;fcLineTop=0;fcSearchShown=true;Rebuild();FCLog("page=2 search_all");}

static void DrawChapter(){
 if(auto sb=FCSceneBitmap())D2DPic(sb,0,0,800,600);
 D2DDim(0,0,800,600,185);D2DDim(16,24,769,576,200);D2DPic(FCBmp(L"panel.png"),0,0,800,600);
 D2DPic(FCBmp(L"banner.png"),0,22,202,56);
 std::wstring title=fcScope>=0?fcChapters[fcScope].title:L"대사 찾기";float tsize=19;while(tsize>12&&FCTextW(title,true,tsize)>132)tsize-=1;D2DText(title,124,50,true,tsize,FC_WHITE,1);
 std::wstring prompt;if(fcScope>=0){auto&ch=fcChapters[fcScope];prompt=DayText(ch.day);auto add=[&](const std::wstring&s){if(!prompt.empty())prompt+=L" · ";prompt+=s;};add(L"장면 "+std::to_wstring(ch.scenes));add(L"대사 "+Num(ch.pages)+L"줄");if(ch.choices)add(L"선택지 "+std::to_wstring(ch.choices));if(ch.views)add(L"시점 전환 "+std::to_wstring(ch.views));}
 else{int hits=0;for(int h:fcSceneHits)hits+=h;prompt=fcQuery.empty()?L"찾을 말을 적으면 모든 장에서 찾습니다.":Num(hits)+L"곳 · 장면 "+Num(int(fcSceneList.size()))+L"개";}
 float psize=13;while(psize>10&&FCTextW(prompt,true,psize)>336)psize-=.5f;D2DText(prompt,418,50,true,psize,FC_PROMPT,1,true,340);
 D2DPic(FCBmp(L"chev_red.png"),596,18,176,32);D2DPic(FCBmp(L"chev_navy.png"),596,50,176,32);
 D2DText(L"흐름으로 돌아가기",684,34,true,12,fcHotPlate==10?RGB(255,236,200):FC_WHITE,1);D2DText(fcScope>=0?L"이 장 처음부터 다시보기":L"이 장면 처음부터 다시보기",684,66,true,12,fcHotPlate==11?RGB(255,236,200):FC_WHITE,1);D2DFill(16,86,770,86.5f,RGB(150,146,150));
 // scene cards
 D2DText(fcQuery.empty()?L"장면":L"찾은 장면",22,99,true,12,FC_PROMPT);int rows=int((560-STOP)/SSTEP);if(!fcSceneList.empty()){wchar_t b[64];swprintf_s(b,L"%d개 중 %d~%d",int(fcSceneList.size()),fcSceneTop+1,std::min(int(fcSceneList.size()),fcSceneTop+rows));D2DText(b,SX1,99,false,10,RGB(150,150,160),2,false);}
 for(int k=0;k<rows&&fcSceneTop+k<int(fcSceneList.size());k++){int s=fcSceneList[fcSceneTop+k];auto&sc=fcScenes[s];float y=STOP+k*SSTEP;bool sel=fcSceneTop+k==fcSceneSel;
  D2D1_ROUNDED_RECT rr=D2D1::RoundedRect(D2D1::RectF(SX0,y,SX1,y+SCARD),4.f,4.f);
  fcBrush->SetColor(FCCol(sel?RGB(112,4,22):RGB(46,8,14)));fcRT->FillRoundedRectangle(rr,fcBrush.Get());
  fcBrush->SetColor(FCCol(sel?RGB(214,206,206):RGB(98,44,52)));fcRT->DrawRoundedRectangle(rr,fcBrush.Get(),sel?.8f:.5f);
  if(!sc.bg.empty()){if(auto t=FCBmp(L"thumb\\"+sc.bg+L".jpg"))D2DPic(t,SX0+5,y+2,64,48);}
  D2DFrameRect(SX0+5,y+2,SX0+69,y+50,RGB(170,166,170),0.6f);
  float tx=SX0+77;int rp=ScenePagesRead(s);if(sc.pages&&rp==sc.pages){D2DCheck(tx,y+12,FC_WHITE);tx+=12;}
  std::wstring name=fcScope>=0?L"장면 "+std::to_wstring(s-fcChapters[fcScope].scene0+1):fcChapters[sc.chapter].cell+L" · "+std::to_wstring(s-fcChapters[sc.chapter].scene0+1);
  D2DText(name,tx,y+12,true,12,rp?FC_WHITE:FC_UNREAD,0,true,SX1-tx-48);
  std::wstring right=fcQuery.empty()?std::to_wstring(sc.pages)+L"줄":std::to_wstring(fcSceneHits[fcSceneTop+k])+L"곳";D2DText(right,SX1-6,y+12,false,9,RGB(178,170,176),2,false);
  if(sc.choices)D2DChoiceIcon(SX1-44,y+9.5f,sc.choices);if(fcHere>=0&&fcNodes[fcHere].scene==s)D2DLeaf(SX1-70,y+5,13);
  if(FCNodeSeen(sc.first))D2DWrap(sc.snippet,SX0+77,y+23,SX1-SX0-84,10,RGB(214,210,216),2);
 }
 if(fcSceneList.empty()&&!fcQuery.empty())D2DText(L"찾은 곳이 없습니다.",SX0+8,STOP+20,false,11,FC_DIM,0,false);
 // search row + list
 D2DText(L"찾기",LX0+4,101,true,11,FC_PROMPT);D2DFill(LX0+30,93,LX0+300,109,RGB(6,6,10));D2DFrameRect(LX0+30,93,LX0+300,109,RGB(126,120,128),0.6f);
 if(!fcQuery.empty())D2DText(fcQuery,LX0+35,101,false,10.5f,FC_WHITE,0,false,262);else if(GetFocus()!=fcSearch)D2DText(L"대사나 이름으로 찾기  (Ctrl+F)",LX0+37,101,false,10,RGB(120,120,130),0,false);
 if(!fcSceneList.empty()){auto&sc=fcScenes[fcSceneList[fcSceneSel]];wchar_t b[96];swprintf_s(b,L"%s · 장면 %d · 대사 %s줄%s",fcChapters[sc.chapter].cell.c_str(),fcSceneList[fcSceneSel]-fcChapters[sc.chapter].scene0+1,Num(sc.pages).c_str(),sc.choices?L" · 선택지 있음":L"");D2DText(b,LX1,101,false,10,RGB(158,156,166),2,false);}
 D2DFill(LX0,115,LX1,115.5f,RGB(70,66,76));
 fcRT->PushAxisAlignedClip(D2D1::RectF(LX0,LTOP-1,LX1+1,LBOT),D2D1_ANTIALIAS_MODE_ALIASED);
 float tx=LX0+22,tw=LX1-tx-30;
 for(int k=0;k<int(fcItems.size());k++){auto&it=fcItems[k];float y=LTOP+float(it.top-fcLineTop)/fcK,yh=float(it.height)/fcK,yb=y+yh;if(yb<LTOP-1||y>LBOT||it.kind<0)continue;bool sel=k==fcItemSel;auto&n=fcNodes[it.node];
  if(it.kind==0){if(sel){D2DTile(L"bar1.png",160,40,1924,144,LX0+0.5f,y,LX1-0.5f,yb-0.5f,230);D2DFrameRect(LX0+0.5f,y,LX1-0.5f,yb-0.5f,RGB(214,206,206),0.6f);}
   if(FCIsRead(it.node))D2DCheck(LX0+8,y+(n.speaker.empty()?0:15)+11,FC_WHITE);
   float yy=y+5;if(!n.speaker.empty()){D2DText(n.speaker,tx,yy+5,true,11,FC_NAME);yy+=15;}D2DWrap(n.text.empty()?L"…":n.text,tx,yy,tw,12,n.speaker.empty()?RGB(222,220,228):FC_WHITE);
   if(fcHere==it.node){D2DLeaf(LX1-52,y+yh/2-7,14);D2DText(L"지금",LX1-56,y+yh/2,false,10,FC_LEAF,2);}D2DFill(LX0+6,yb-0.5f,LX1-6,yb,RGB(52,48,58));}
  else if(it.kind==1||it.kind==3){D2DText(it.kind==1?n.label:L"시점 전환",tx,y+9,true,11,FC_PROMPT);D2DText(L"고르면 그 갈래로 이어서 봅니다",tx+(it.kind==1?50:56),y+9.5f,false,9,FC_DIM,0,false);}
  else if(it.kind==2||it.kind==4){bool chosen=FCIsRead(it.node);std::wstring art=sel?L"bar1.png":(it.kind==4?(n.value==0?L"bar0.png":L"bar2.png"):(chosen?L"bar2.png":L"bar0.png"));float bw=380,bh=26,bx=(LX0+LX1)/2-bw/2;D2DPlate(art,bx,y+2,bw,bh,.04f);D2DText(n.text,(LX0+LX1)/2,y+15,it.kind==4,12,FC_WHITE,1);
   if(chosen)D2DText(L"예전에 고른 쪽",bx+bw+6,y+15,false,9,RGB(150,170,230),0,false);if(fcHere==it.node)D2DLeaf(bx-18,y+7,14);}
  else if(it.kind==5){if(sel)D2DTile(L"bar1.png",160,40,1924,144,LX0+0.5f,y,LX1-0.5f,yb-0.5f,200);D2DText(n.text,tx,y+12,false,11,RGB(176,174,184),0,false);D2DFill(LX0+6,yb-0.5f,LX1-6,yb,RGB(52,48,58));}}
 fcRT->PopAxisAlignedClip();
 if(fcItems.empty())D2DText(fcQuery.empty()?L"이 장면에는 대사가 없습니다.":L"찾은 대사가 없습니다.",LX0+22,LTOP+16,false,11,FC_DIM,0,false);
 int view=int((LBOT-LTOP)*fcK);if(fcItemsHeight>view){float t0=37+(560-37)*float(fcLineTop)/fcItemsHeight,t1=37+(560-37)*float(fcLineTop+view)/fcItemsHeight;D2DFill(772.5f,t0,781.5f,t1,RGB(214,196,196));}
 std::wstring see=L"이 대사부터 다시보기";if(!fcItems.empty()){int k=fcItems[fcItemSel].kind;if(k==2)see=L"이 선택으로 다시보기";else if(k==4)see=L"이 시점으로 다시보기";else if(k==5)see=L"이 갈래부터 다시보기";}
 D2DPlate(fcHotPlate==12?L"bar2.png":L"bar1.png",363,524,230,28,.04f);D2DText(see,472,538,true,13.5f,FC_WHITE,1);D2DText(L"Enter",563,538,false,9,RGB(150,150,160),0,false);
 D2DPlate(fcHotPlate==13?L"bar2.png":L"bar1.png",600,524,170,28,.04f);D2DText(L"여기서부터 본편으로",685,538,true,12,RGB(214,210,216),1);
 D2DText(fcStatus.empty()?(fcReplay?L"다시보기 중 · 이 장이 끝나면 흐름으로 돌아옵니다":fcProtected?L"본편 검수 중 · 저장은 검수용 폴더로 따로 갑니다":L"다시보기: 이 장이 끝나면 흐름으로 · 본편으로: 검수용 저장으로 이어짐"):fcStatus,566,562,false,9,RGB(140,140,150),1,false);
}

// ------------------------------------------------------------------------------------------------ help & ask
static void DrawHelp(){
 D2DDim(0,0,800,600,170);D2DFill(190,118,610,486,RGB(10,9,13));D2DFrameRect(190,118,610,486,RGB(150,146,150),0.8f);D2DFrameRect(194,122,606,482,RGB(70,64,76),0.6f);
 struct Row {const wchar_t*keys,*what;};static const Row map[]={{L"칸 누르기 · Enter",L"그 장 열기"},{L"방향키",L"칸 옮기기"},{L"Tab · 보라 판",L"본편 / 최종편"},{L"G · 금빛 판",L"지금 자리로"},{L"Esc · F11",L"닫고 원래 대사로"}};
 static const Row chap[]={{L"↑ ↓",L"대사 고르기"},{L"← →",L"장면 고르기"},{L"Enter · 두 번 누르기",L"그 자리부터 다시보기"},{L"Ctrl+F · 찾기 칸",L"대사 찾기"},{L"Esc · 오른쪽 클릭",L"흐름으로"}};
 auto block=[&](float y,const wchar_t*head,const Row*rows,int n){D2DText(head,214,y,true,13,FC_PROMPT);y+=22;for(int i=0;i<n;i++){D2DText(rows[i].keys,226,y,false,11.5f,FC_WHITE,0,false);D2DText(rows[i].what,392,y,false,11.5f,RGB(214,210,216),0,false);y+=20;}return y;};
 float y=block(144,L"흐름",map,5);y=block(y+8,L"장 안",chap,5);D2DFill(214,y+2,586,y+2.5f,RGB(70,64,76));
 D2DLeaf(216,y+10,13);D2DText(L"지금 자리",233,y+16,false,11,FC_WHITE,0,false);D2DCheck(312,y+16,FC_WHITE);D2DText(L"다 읽은 곳",326,y+16,false,11,FC_WHITE,0,false);D2DPlate(L"bar2.png",410,y+10,60,12,.06f);D2DText(L"예전에 고른 선택지",476,y+16,false,11,FC_WHITE,0,false);
 D2DText(L"아무 키나 누르면 닫힙니다",400,y+40,false,10,FC_DIM,1,false);
}

static const wchar_t*fcAsk=nullptr,*fcAskSub=nullptr;static bool fcAskNever=false;static int fcAskHot=-1;
static const RECT fcAskYes{300,330,390,356},fcAskNo{410,330,500,356},fcAskBox{300,368,500,386};
static void FCAskPanel(){
 D2DDim(0,0,800,600,140);
 D2DFill(220,250,580,400,RGB(10,9,13));D2DFrameRect(220,250,580,400,RGB(150,146,150),0.8f);
 D2DText(fcAsk,400,fcAskSub?286.f:296.f,true,16,FC_WHITE,1);if(fcAskSub)D2DText(fcAskSub,400,308,false,11,RGB(214,210,216),1,false);
 auto plate=[&](const RECT&b,const wchar_t*t,int k){D2DPlate(L"plate_crimson.png",float(b.left),float(b.top),float(b.right-b.left),float(b.bottom-b.top),.07f);D2DText(t,(b.left+b.right)/2.f,(b.top+b.bottom)/2.f,true,13,fcAskHot==k?RGB(255,236,200):FC_WHITE,1);};
 plate(fcAskYes,L"예  Enter",0);plate(fcAskNo,L"아니요  Esc",1);
 D2DFrameRect(304,371,316,383,RGB(200,196,200),0.8f);if(fcAskNever)D2DCheck(305,377,FC_WHITE);D2DText(L"두 번 다시 묻지 않기 (Space)",322,377,false,11,fcAskHot==2?RGB(255,236,200):RGB(214,210,216),0,false);
}
static void FCSceneCover(){
 if(auto sb=FCSceneBitmap())D2DPic(sb,0,0,800,600);
 if(fcAsk){FCAskPanel();return;}
 D2DDim(0,0,800,600,150);D2DText(fcCoverText,400,300,true,17,FC_WHITE,1);
}
static void FCPageDraw(){
 if(blOpen){BlDraw();if(fcAsk)FCAskPanel();return;}   // d2dbacklog.inc: 새 기록 화면(묻기는 그 위에)
 if(fcOverScene){FCSceneCover();return;}
 if(fcPage<2)DrawMap(fcPage);else DrawChapter();
 if(fcHelp)DrawHelp();
 if(fcAsk)FCAskPanel();
 if(fcCover&&!fcOpen){D2DDim(0,0,800,600,150);D2DText(fcCoverText,400,300,true,17,FC_WHITE,1);}
}

// ------------------------------------------------------------------------------------------------ layout, render, snapshot, parallel pre-warm
static void FCLayout(){
 RECT r{};GetClientRect(fcWindow?fcWindow:Game(),&r);
 View v{};int w=r.right,h=r.bottom;if(w*3>h*4)w=h*4/3;else h=w*3/4;v={(r.right-w)/2,(r.bottom-h)/2,w,h};
 if(v.w!=fcView.w||v.h!=fcView.h)FCClearFonts();
 fcView=v;fcK=std::max(.1f,v.w/800.f);
}

static void FCRender(HWND,HDC target=nullptr,bool copyToDC=false){
 LONGLONG t0=Now();FCLayout();
 if(!FCD2DEnsureTarget())return;
 RECT r{};GetClientRect(fcWindow,&r);
 fcRT=fcHrt.Get();fcRTctx=fcDctx.Get();
 fcHrt->BeginDraw();
 fcHrt->SetTransform(D2D1::Matrix3x2F::Identity());
 fcHrt->Clear(D2D1::ColorF(0,0,0));
 fcHrt->SetTransform(D2D1::Matrix3x2F::Scale(fcK,fcK)*D2D1::Matrix3x2F::Translation(float(fcView.x),float(fcView.y)));
 FCPageDraw();
 if(copyToDC&&target){
  Microsoft::WRL::ComPtr<ID2D1GdiInteropRenderTarget> gdi;
  HDC srcDc=nullptr;
  if(SUCCEEDED(fcHrt.As(&gdi))&&SUCCEEDED(gdi->GetDC(D2D1_DC_INITIALIZE_MODE_COPY,&srcDc))&&srcDc){
   BitBlt(target,0,0,r.right,r.bottom,srcDc,0,0,SRCCOPY);
   RECT empty{};gdi->ReleaseDC(&empty);
  }
 }
 HRESULT hr=fcHrt->EndDraw();
 if(hr==D2DERR_RECREATE_TARGET){FCD2DDropTarget();if(!Off(OFF_REDRAWLOST)&&fcWindow)InvalidateRect(fcWindow,nullptr,FALSE);}   // review fix (A2): the lost frame never reached the screen
 double ms=Ms(t0);
 if(blOpen)BlFrame(ms);else if(logFile){fprintf(logFile,"inflow render page=%d ms=%.1f size=%ldx%ld d2d=1\n",fcPage,ms,r.right,r.bottom);if(probe||perf||hitch)fflush(logFile);}
}

static void FCSnapshot(){
 if(!probe||!GetEnvironmentVariableW(L"RECON_FLOW_PROBE",nullptr,0))return;
 RECT r{};GetClientRect(fcWindow,&r);if(r.right<1||r.bottom<1)return;
 BITMAPINFO info{};int stride=(r.right*3+3)&~3;info.bmiHeader={sizeof(BITMAPINFOHEADER),r.right,-r.bottom,1,24,BI_RGB,DWORD(stride*r.bottom),0,0,0,0};
 void*bits=nullptr;HDC screen=GetDC(fcWindow),dc=CreateCompatibleDC(screen);HBITMAP bitmap=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&bits,nullptr,0);
 if(!bitmap||!dc){if(bitmap)DeleteObject(bitmap);if(dc)DeleteDC(dc);ReleaseDC(fcWindow,screen);return;}
 auto old=SelectObject(dc,bitmap);FCRender(fcWindow,dc,true);GdiFlush();
 static unsigned shot=0;wchar_t dir[MAX_PATH],path[MAX_PATH];swprintf_s(dir,L"%s\\qa",root);CreateDirectoryW(dir,nullptr);swprintf_s(path,L"%s\\inflow-%02u.bmp",dir,shot++);
 FILE*f=nullptr;if(!_wfopen_s(&f,path,L"wb")&&f){BITMAPFILEHEADER head{};head.bfType=0x4d42;head.bfOffBits=sizeof(head)+sizeof(BITMAPINFOHEADER);head.bfSize=head.bfOffBits+stride*r.bottom;fwrite(&head,sizeof(head),1,f);fwrite(&info.bmiHeader,sizeof(BITMAPINFOHEADER),1,f);fwrite(bits,1,stride*r.bottom,f);fclose(f);}
 SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);ReleaseDC(fcWindow,screen);
 char b[64];sprintf_s(b,"snapshot page=%d",fcPage);FCLog(b);
}

// 2-phase background warm-up:
// Phase 1 (~30 ms): decode the 13 core UI PNGs in parallel and publish immediately so first F11 open is instant!
// Phase 2 (LOWEST priority, yields while map is open): decode scene thumbnails in small batches so chapter scrolling is instant too!
static std::atomic<bool> fcWarmStarted{false};
static void FCEnsureWindow();
static void FCWarm(){
 SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
 CoInitializeEx(nullptr,COINIT_MULTITHREADED);
 LONGLONG t0=Now();
 static const wchar_t* core[]={L"frame.png",L"panel.png",L"banner.png",L"chev_red.png",L"chev_navy.png",L"plate_crimson.png",L"plate_navy.png",L"stone_navy.png",L"stone_gray.png",L"bar0.png",L"bar1.png",L"bar2.png",L"leaf.png"};
 std::vector<std::pair<std::wstring,FCPreImg>> decoded(std::size(core));
 std::vector<int> idx(std::size(core));std::iota(idx.begin(),idx.end(),0);
 std::for_each(std::execution::par,idx.begin(),idx.end(),[&](int i){
  decoded[size_t(i)].first=core[i];
  FCDecodeToPBGRA(core[i],decoded[size_t(i)].second);
 });
 AcquireSRWLockExclusive(&fcPreLock);
 for(auto& kv:decoded)if(kv.second.w&&kv.second.h)fcPreMap.emplace(std::move(kv.first),std::move(kv.second));
 ReleaseSRWLockExclusive(&fcPreLock);
 double coreMs=Ms(t0);
 // Phase 2: quietly pre-decode thumbnails at LOWEST priority without contending with F11 open
 SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
 std::vector<std::wstring> thumbs;
 {
  wchar_t pat[MAX_PATH];swprintf_s(pat,L"%s\\storymap\\thumb\\*.jpg",root);
  WIN32_FIND_DATAW fd{};HANDLE h=FindFirstFileW(pat,&fd);
  if(h!=INVALID_HANDLE_VALUE){do{if(!(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY))thumbs.push_back(std::wstring(L"thumb\\")+fd.cFileName);}while(FindNextFileW(h,&fd));FindClose(h);}
 }
 for(const auto& tn:thumbs){
  while(fcOpen)Sleep(30);
  FCPreImg im;
  if(FCDecodeToPBGRA(tn,im)){
   AcquireSRWLockExclusive(&fcPreLock);fcPreMap.emplace(tn,std::move(im));ReleaseSRWLockExclusive(&fcPreLock);
  }
 }
 if(logFile){fprintf(logFile,"inflow warm core_ms=%.1f total_ms=%.1f images=%zu done=1 d2d=1\n",coreMs,Ms(t0),std::size(core)+thumbs.size());if(probe||perf||hitch)fflush(logFile);}
 CoUninitialize();
}
static void FCWarmStart(){if(fcWarmStarted||!titleReady||!FCLoad())return;fcWarmStarted=true;
 game=Game();if(game){FCEnsureWindow();if(fcWindow){RECT r{};GetClientRect(game,&r);if(r.right>0&&r.bottom>0)MoveWindow(fcWindow,0,0,r.right,r.bottom,FALSE);FCD2DEnsureTarget();}}
 std::thread(FCWarm).detach();}

static void FCRedraw(){InvalidateRect(fcWindow,nullptr,FALSE);FCSnapshot();}
static void FCJumpNode(int node,bool replay=false){if(node<0)return;if(!FCNodeShown(node)){FCNotYet();return;}FCSound("push");bool fresh=replay&&!fcReplay;
 if(fresh){fcReplayWasProtected=fcProtected;fcHereBefore=fcHere;bool title=FCAtTitle();fcReplayHasSave=!title&&FCSaveReturn();char t[96];sprintf_s(t,"replay_start at_title=%d return_save=%d",int(title),int(fcReplayHasSave));FCLog(t);}
 char b[96];sprintf_s(b,"jump order=%d replay=%d",fcNodes[node].order,int(replay));FCLog(b);
 if(FCPrepare(node,replay)){if(replay){fcReplay=true;fcReplayChapter=fcNodes[node].chapter;fcReplayStage=1;}else if(fcReplay){fcReplay=false;fcReplayStage=0;fcTitleBefore[0]=0;}
  fcOpen=false;FCCover(true,replay?L"다시보기 준비 중…":L"그 자리로 가는 중…");}
 else FCRedraw();}
static int fcAskNode=-1;
static std::wstring FCJumpIni(){wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\backlog.ini",root);return p;}
static void FCAskMain(int node){if(GetPrivateProfileIntW(L"flow",L"main_ask",1,FCJumpIni().c_str())==0){FCJumpNode(node,false);return;}
 FCSound("push");fcAskNode=node;fcAsk=L"이 지점까지 게임을 빠르게 돌립니다.";fcAskSub=SeedsReady()?L"미리 저장해 둔 가까운 지점에서부터 감아 옵니다.":L"처음부터 감아 오기 때문에 시간이 걸립니다.";fcAskNever=false;fcAskHot=-1;FCRedraw();}
static void FCAskAnswer(bool yes){int node=fcAskNode;fcAskNode=-1;fcAsk=fcAskSub=nullptr;if(yes&&fcAskNever)WritePrivateProfileStringW(L"flow",L"main_ask",L"0",FCJumpIni().c_str());
 if(yes)FCJumpNode(node,false);else{FCSound("cancel");FCRedraw();}}
static void FCJump(bool replay=true){if(fcItems.empty())return;auto&it=fcItems[fcItemSel];if(!(it.kind==0||it.kind==2||it.kind==4||it.kind==5))return;if(replay)FCJumpNode(it.node,true);else FCAskMain(it.node);}
static void ShowSearch(bool show){fcSearchShown=show;if(!fcSearch)return;if(show){RECT b=PR(LX0+33,94.5f,LX0+298,107.5f);MoveWindow(fcSearch,b.left,b.top,b.right-b.left,b.bottom-b.top,TRUE);SendMessageW(fcSearch,WM_SETFONT,(WPARAM)FCFont(false,10.5f),TRUE);ShowWindow(fcSearch,SW_SHOW);SetFocus(fcSearch);}else{ShowWindow(fcSearch,SW_HIDE);SetFocus(fcWindow);}}
static void BackToMap(){FCSound("cancel");ShowSearch(false);if(fcScope>=0)fcCursor=fcScope;fcPage=fcCursor>=0?fcChapters[fcCursor].page:0;fcStatus.clear();FCLog("page=map");FCRedraw();}
static void GoCurrent(){if(fcHere<0){FCSound("cancel");fcStatus=L"아직 읽은 자리가 없습니다.";FCRedraw();return;}int c=fcNodes[fcHere].chapter;if(fcPage<2&&fcCursor==c){OpenChapter(c,fcHere);FCRedraw();return;}FCSound("push");fcCursor=c;fcPage=fcChapters[c].page;fcStatus.clear();FCRedraw();}
static void MoveCursor(int dx,int dy){if(fcCursor<0||fcChapters[fcCursor].page!=fcPage){for(int i=0;i<int(fcChapters.size());i++)if(fcChapters[i].page==fcPage&&FCChapterSeen(i)){fcCursor=i;break;}FCSound("on",true);FCRedraw();return;}auto&c=fcChapters[fcCursor];float cx=(c.x0+c.x1)/2,cy=(c.y0+c.y1)/2;int best=-1;float score=1e9f;
 for(int i=0;i<int(fcChapters.size());i++){auto&o=fcChapters[i];if(i==fcCursor||o.page!=fcPage||!FCChapterSeen(i))continue;float ox=(o.x0+o.x1)/2,oy=(o.y0+o.y1)/2;float along=dx?(ox-cx)*dx:(oy-cy)*dy;if(along<=1)continue;
  float overlap=dx?std::min(o.y1,c.y1)-std::max(o.y0,c.y0):std::min(o.x1,c.x1)-std::max(o.x0,c.x0);float cross=overlap>.5f?0.f:20.f-std::min(0.f,overlap);float s=along+cross*8+(dx?fabsf(oy-cy):fabsf(ox-cx))*.3f;if(s<score){score=s;best=i;}}
 if(best>=0){fcCursor=best;FCSound("on",true);}fcStatus.clear();char b[48];sprintf_s(b,"cursor=%d",fcCursor);FCLog(b);FCRedraw();}
static void PickScene(int k);
static void SceneStep(int d){if(fcSceneList.empty())return;PickScene(std::clamp(fcSceneSel+d,0,int(fcSceneList.size())-1));}
static void SearchChanged(){wchar_t q[256]{};if(fcSearch)GetWindowTextW(fcSearch,q,256);fcQuery=q;fcSceneSel=0;fcSceneTop=0;fcItemSel=0;fcLineTop=0;Rebuild();int hits=0;for(int h:fcSceneHits)hits+=h;char b[96];sprintf_s(b,"search len=%d scenes=%d hits=%d items=%d",int(fcQuery.size()),int(fcSceneList.size()),hits,int(fcItems.size()));FCLog(b);FCRedraw();}
static void SetPage(int p){if(p<2&&!FCPageSeen(p)){FCNotYet();return;}FCSound("push");fcPage=p;fcHover=-1;fcStatus.clear();char b[32];sprintf_s(b,"page=%d",fcPage);FCLog(b);FCRedraw();}
static void PickScene(int k){if(k!=fcSceneSel)FCSound("on",true);fcSceneSel=k;fcItemSel=0;fcLineTop=0;Rebuild();EnsureSceneVisible();char b[64];sprintf_s(b,"scene=%d items=%d",fcSceneList.empty()?-1:fcSceneList[fcSceneSel],int(fcItems.size()));FCLog(b);FCRedraw();}
static WNDPROC fcOldEditProc=nullptr;
static bool fcComposing=false;
static bool FCComposing(HWND h){HIMC c=ImmGetContext(h);bool yes=fcComposing;if(c){yes=yes||ImmGetCompositionStringW(c,GCS_COMPSTR,nullptr,0)>0;ImmReleaseContext(h,c);}return yes;}
static LRESULT CALLBACK FCEditProc(HWND h,UINT m,WPARAM w,LPARAM l){
 if(m==WM_IME_STARTCOMPOSITION)fcComposing=true;
 if(m==WM_IME_ENDCOMPOSITION)fcComposing=false;
 if(m==WM_KEYDOWN&&!FCComposing(h)){
  if(w==VK_RETURN){if(blOpen)BlSearchStep(GetKeyState(VK_SHIFT)<0?1:-1);else SearchChanged();return 0;}
  if(w==VK_UP||w==VK_DOWN||w==VK_PRIOR||w==VK_NEXT||w==VK_ESCAPE||w==VK_F11||w==VK_F1)return SendMessageW(GetParent(h),m,w,l);
 }
 if(m==WM_CHAR&&(w==VK_RETURN||w==VK_ESCAPE||w=='\t'))return 0;
 return CallWindowProcW(fcOldEditProc,h,m,w,l);
}

static void FCClose(){if(fcOpen)FCSound("cancel");fcOpen=false;}
static void FCToChronicle(){
 if(!FCChronicleReachable()||!ConsoleChoose(10,true)){fcStatus=L"연표는 이야기 중에 연 흐름에서만 갈 수 있습니다";FCSound("cancel");InvalidateRect(fcWindow,nullptr,FALSE);FCLog("to_chronicle refused");return;}
 FCSound("push");fcCoverChronicle=true;fcOpen=false;FCCover(true,L"");FCLog("to_chronicle");}
void FCChronicleUp(){if(!fcCoverChronicle)return;fcCoverChronicle=false;FCCover(false);FCLog("chronicle_up");}

static LRESULT CALLBACK FCProc(HWND h,UINT m,WPARAM w,LPARAM l){int x=(short)LOWORD(l),y=(short)HIWORD(l);
 if(blOpen&&!(m==WM_TIMER&&w==FC_REOPEN_TIMER))return BlProc(h,m,w,l);   // d2dbacklog.inc: 새 기록 화면이 열린 동안
 if(m==WM_TIMER&&w==FC_REOPEN_TIMER){ULONGLONG now=GetTickCount64();
  if(fcReopen==3&&((now-lastLoadTick>120&&now-fcReopenArm>80)||now-fcReopenArm>8000)){KillTimer(h,FC_REOPEN_TIMER);fcReopen=0;PostMessageW(Game(),WM_FCREOPEN,0,0);}return 0;}
 if(fcCover&&!fcOpen){if(m==WM_TIMER&&w==FC_COVER_TIMER){if(GetTickCount64()-fcCoverSince>(fcCoverChronicle?3000u:120000u)){FCLog("cover_timeout");if(!fcCoverChronicle&&fcLoading){fcLoading=false;fcQueued=false;flowFast.value=flowWarmStage=0;fcStoryEntered=false;FastStubFinish();*(int*)0x494894=*(int*)0x494898=*(int*)0x4948a0=0;FCLog("cover_timeout: fast run stopped");}fcCoverChronicle=false;FCCover(false);}return 0;}if(FCInputMessage(m)||m==WM_MOUSELEAVE)return 0;}
 if(fcAsk&&fcOpen&&!fcOverScene){auto hit=[&](){float lx=LX(x),ly=LY(y);const RECT*r[3]={&fcAskYes,&fcAskNo,&fcAskBox};for(int k=0;k<3;k++)if(lx>=r[k]->left&&lx<r[k]->right&&ly>=r[k]->top&&ly<r[k]->bottom)return k;return -1;};
  if(m==WM_KEYDOWN){if(w==VK_RETURN||w=='Y')FCAskAnswer(true);else if(w==VK_ESCAPE||w=='N')FCAskAnswer(false);else if(w==VK_SPACE){fcAskNever=!fcAskNever;FCRedraw();}return 0;}
  if(m==WM_MOUSEMOVE){int k=hit();if(k!=fcAskHot){fcAskHot=k;FCRedraw();}return 0;}
  if(m==WM_LBUTTONUP){int k=hit();if(k==0)FCAskAnswer(true);else if(k==1)FCAskAnswer(false);else if(k==2){fcAskNever=!fcAskNever;FCRedraw();}return 0;}
  if(m==WM_RBUTTONUP){FCAskAnswer(false);return 0;}if(FCInputMessage(m)&&m!=WM_TIMER&&m!=WM_COMMAND)return 0;}
 switch(m){case WM_ERASEBKGND:return 1;
 case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(h,&ps);FCRender(h,nullptr,false);EndPaint(h,&ps);return 0;}
 case WM_PRINT:case WM_PRINTCLIENT:FCRender(h,(HDC)w,l!=0);return 0;
 case WM_SIZE:FCLayout();if(fcHrt){RECT cr{};GetClientRect(h,&cr);if(cr.right>0&&cr.bottom>0){fcHrt->Resize(D2D1::SizeU(UINT32(cr.right),UINT32(cr.bottom)));fcHrtW=cr.right;fcHrtH=cr.bottom;}}if(fcSearchShown)ShowSearch(true);return 0;
 case WM_CTLCOLOREDIT:{static HBRUSH b=CreateSolidBrush(RGB(6,6,10));SetTextColor((HDC)w,FC_WHITE);SetBkColor((HDC)w,RGB(6,6,10));return (LRESULT)b;}
 case WM_COMMAND:if(HIWORD(w)==EN_CHANGE&&reinterpret_cast<HWND>(l)==fcSearch){SearchChanged();}return 0;
 case WM_KEYDOWN:{if(fcHelp){fcHelp=false;if(w!=VK_F11)FCSound("cancel");FCRedraw();if(w!=VK_F11)return 0;}if(w==VK_F11){FCClose();return 0;}if(w==VK_F1){FCSound("push");fcHelp=true;FCRedraw();return 0;}
  if(fcPage<2){if(w==VK_ESCAPE){FCClose();return 0;}if(w==VK_TAB){SetPage(1-fcPage);return 0;}if(w=='G'){GoCurrent();return 0;}
   if(w==VK_LEFT)MoveCursor(-1,0);else if(w==VK_RIGHT)MoveCursor(1,0);else if(w==VK_UP)MoveCursor(0,-1);else if(w==VK_DOWN)MoveCursor(0,1);else if(w==VK_RETURN&&fcCursor>=0){OpenChapter(fcCursor,fcHere>=0&&fcNodes[fcHere].chapter==fcCursor?fcHere:-1);FCRedraw();}else if(w=='F'&&(GetKeyState(VK_CONTROL)&0x8000)){OpenSearchAll();ShowSearch(true);FCRedraw();}return 0;}
  if(w==VK_ESCAPE){BackToMap();return 0;}if(w==VK_RETURN){FCJump();return 0;}if(w=='F'&&(GetKeyState(VK_CONTROL)&0x8000)){ShowSearch(true);FCRedraw();return 0;}
  if(w==VK_LEFT||w==VK_RIGHT){SceneStep(w==VK_LEFT?-1:1);return 0;}
  if(w==VK_UP||w==VK_DOWN||w==VK_PRIOR||w==VK_NEXT||w==VK_HOME||w==VK_END){if(w==VK_HOME)fcItemSel=SelectableStep(-1,1);else if(w==VK_END)fcItemSel=SelectableStep(int(fcItems.size()),-1);else{int steps=(w==VK_PRIOR||w==VK_NEXT)?8:1,d=(w==VK_UP||w==VK_PRIOR)?-1:1;for(int i=0;i<steps;i++)fcItemSel=SelectableStep(fcItemSel,d);}EnsureItemVisible();char b[80];sprintf_s(b,"item=%d kind=%d order=%d",fcItemSel,fcItems.empty()?-1:fcItems[fcItemSel].kind,fcItems.empty()?-1:fcNodes[fcItems[fcItemSel].node].order);FCLog(b);FCRedraw();return 0;}
  return 0;}
 case WM_MOUSEWHEEL:{POINT p{(short)LOWORD(l),(short)HIWORD(l)};ScreenToClient(h,&p);int delta=(short)HIWORD(w)/WHEEL_DELTA;if(fcPage==2){if(LX(p.x)<SX1+4){fcSceneTop=std::clamp(fcSceneTop-delta,0,std::max(0,int(fcSceneList.size())-int((560-STOP)/SSTEP)));}else{int view=int((LBOT-LTOP)*fcK);fcLineTop=std::clamp(fcLineTop-delta*int(48*fcK),0,std::max(0,fcItemsHeight-view));}FCLog("wheel");FCRedraw();}return 0;}
 case WM_MOUSEMOVE:{TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,h,0};TrackMouseEvent(&t);int hot=-1,hov=-1;if(fcPage<2){hot=PlateHit(x,y);hov=MapHit(x,y);}else{float lx=LX(x),ly=LY(y);if(lx>=596&&lx<772&&ly>=18&&ly<50)hot=10;else if(lx>=596&&lx<772&&ly>=50&&ly<82)hot=11;else if(lx>=363&&lx<593&&ly>=524&&ly<552)hot=12;else if(lx>=600&&lx<770&&ly>=524&&ly<552)hot=13;}
  if(hot!=fcHotPlate||hov!=fcHover){if(hov!=fcHover){char b[32];sprintf_s(b,"hover=%d",hov);FCLog(b);}if((hot>=0&&hot!=fcHotPlate)||(hov>=0&&hov!=fcHover))FCSound("on",true);fcHotPlate=hot;fcHover=hov;InvalidateRect(h,nullptr,FALSE);}return 0;}
 case WM_MOUSELEAVE:if(fcHotPlate!=-1||fcHover!=-1){fcHotPlate=-1;fcHover=-1;InvalidateRect(h,nullptr,FALSE);}return 0;
 case WM_RBUTTONUP:if(fcHelp){fcHelp=false;FCSound("cancel");FCRedraw();return 0;}if(fcPage==2)BackToMap();else FCClose();return 0;
 case WM_LBUTTONDOWN:SetFocus(fcSearchShown&&fcPage==2?fcSearch:h);return 0;
 case WM_LBUTTONUP:{if(fcHelp){fcHelp=false;FCSound("cancel");FCRedraw();return 0;}float lx=LX(x),ly=LY(y);
  if(fcPage<2){int p=PlateHit(x,y);if(p==0){SetPage(1-fcPage);return 0;}if(p==1){OpenSearchAll();ShowSearch(true);FCRedraw();return 0;}if(p==2){if(fcReplay){fcReturnWait=true;FCClose();}else GoCurrent();return 0;}if(p==3){FCClose();return 0;}if(p==4){FCToChronicle();return 0;}int c=MapHit(x,y);if(c>=0){fcCursor=c;OpenChapter(c,fcHere>=0&&fcNodes[fcHere].chapter==c?fcHere:-1);FCRedraw();}return 0;}
  if(lx>=596&&lx<772&&ly>=18&&ly<50){BackToMap();return 0;}
  if(lx>=596&&lx<772&&ly>=50&&ly<82){if(fcScope>=0&&!fcChapters[fcScope].nodes.empty())FCJumpNode(fcChapters[fcScope].nodes.front(),true);else if(!fcSceneList.empty())FCJumpNode(fcScenes[fcSceneList[fcSceneSel]].first,true);return 0;}
  if(lx>=363&&lx<593&&ly>=524&&ly<552){FCJump(true);return 0;}if(lx>=600&&lx<770&&ly>=524&&ly<552){FCJump(false);return 0;}
  if(lx>=LX0+30&&lx<LX0+300&&ly>=93&&ly<109){ShowSearch(true);FCRedraw();return 0;}
  if(lx>=SX0&&lx<SX1&&ly>=STOP){int k=fcSceneTop+int((ly-STOP)/SSTEP);if(k<int(fcSceneList.size())&&ly-STOP-(k-fcSceneTop)*SSTEP<SCARD)PickScene(k);return 0;}
  if(lx>=LX0&&lx<LX1&&ly>=LTOP&&ly<LBOT){int py=y-PY(LTOP)+fcLineTop;for(int k=0;k<int(fcItems.size());k++)if(py>=fcItems[k].top&&py<fcItems[k].top+fcItems[k].height&&fcItems[k].kind!=1&&fcItems[k].kind!=3&&fcItems[k].kind>=0){fcItemSel=k;char b[80];sprintf_s(b,"item=%d kind=%d order=%d",k,fcItems[k].kind,fcNodes[fcItems[k].node].order);FCLog(b);FCRedraw();break;}}return 0;}
 case WM_LBUTTONDBLCLK:{float lx=LX(x),ly=LY(y);if(fcPage==2){if(lx>=LX0&&lx<LX1&&ly>=LTOP&&ly<LBOT){FCJump();return 0;}if(lx>=SX0&&lx<SX1&&ly>=STOP&&!fcSceneList.empty()){FCJumpNode(fcScenes[fcSceneList[fcSceneSel]].first,true);return 0;}}return 0;}
 case WM_CLOSE:FCClose();return 0;}return DefWindowProcW(h,m,w,l);}

static void FCDrainInput(){MSG m;while(PeekMessageW(&m,Game(),WM_KEYFIRST,WM_KEYLAST,PM_REMOVE)){}while(PeekMessageW(&m,Game(),WM_MOUSEFIRST,WM_MOUSELAST,PM_REMOVE)){}memset((void*)0x4e9afc,0,256);}
static void FCEnsureWindow(){if(fcWindow)return;
 WNDCLASSW wc{};wc.lpfnWndProc=FCProc;wc.hInstance=GetModuleHandleW(L"ReconquistaHD.dll");wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));wc.lpszClassName=L"ReconquistaInGameFlow";wc.style=CS_DBLCLKS;RegisterClassW(&wc);fcWindow=CreateWindowExW(0,wc.lpszClassName,L"이야기 흐름",WS_CHILD|WS_CLIPCHILDREN,0,0,1,1,game,nullptr,wc.hInstance,nullptr);
 fcSearch=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|ES_AUTOHSCROLL,0,0,1,1,fcWindow,(HMENU)0x7e51,wc.hInstance,nullptr);if(fcSearch)fcOldEditProc=(WNDPROC)SetWindowLongPtrW(fcSearch,GWLP_WNDPROC,(LONG_PTR)FCEditProc);}
static void OpenFlowChart(){Init();LONGLONG topen=Now();FCLog("open_request");if(fcOpen||fcLoading||blOpen)return;if(!FCLoad()){MessageBoxW(Game(),L"이야기 흐름 자료를 읽을 수 없습니다.",L"이야기 흐름",MB_OK|MB_ICONERROR);return;}game=Game();
 using EnableImeFn=BOOL(WINAPI*)(HWND,BOOL);
 auto enableIme=(EnableImeFn)GetProcAddress(GetModuleHandleW(L"user32.dll"),"WINNLSEnableIME");
 BOOL oldIme=enableIme?enableIme(game,TRUE):TRUE;
 FCEnsureWindow();fcOverScene=false;
 if(!fcWindow){if(enableIme)enableIme(game,oldIme);return;}if(fcSearch)ImmAssociateContextEx(fcSearch,nullptr,IACE_DEFAULT);fcComposing=false;fcOpen=true;fcOpenedTick=GetTickCount();RECT r{};GetClientRect(game,&r);MoveWindow(fcWindow,0,0,r.right,r.bottom,TRUE);FCLayout();CaptureScene();
 fcHelp=false;fcStatus.clear();fcHover=-1;fcHotPlate=-1;ShowSearch(false);if(fcReopenChapter>=0){fcCursor=fcReopenChapter;fcReopenChapter=-1;}else if(fcHere>=0){fcCursor=fcNodes[fcHere].chapter;}else if(fcCursor<0)fcCursor=0;fcPage=fcChapters[fcCursor].page;
 ShowWindow(fcWindow,SW_SHOW);SetWindowPos(fcWindow,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);SetFocus(fcWindow);fcFromChronicle=cproto::MapUp();PostMessageW(game,WM_APP+81,0,0);FCSound("on2");UpdateWindow(fcWindow);
 char b[120];sprintf_s(b,"opened here=%d cursor=%d page=%d ms=%.1f",fcHere>=0?fcNodes[fcHere].order:-1,fcCursor,fcPage,Ms(topen));FCLog(b);FCSnapshot();
 MSG msg{};bool quit=false;while(fcOpen){BOOL got=GetMessageW(&msg,nullptr,0,0);if(got<=0){quit=got==0;break;}
  if(msg.hwnd!=fcSearch&&msg.message==WM_KEYDOWN&&(msg.wParam==VK_ESCAPE||msg.wParam==VK_F11||msg.wParam==VK_RETURN||msg.wParam==VK_F1)){if(msg.wParam!=VK_F11||!(msg.lParam&(1L<<30)))FCProc(fcWindow,msg.message,msg.wParam,msg.lParam);continue;}
  if(msg.hwnd==game&&FCInputMessage(msg.message))continue;if(msg.hwnd==game&&msg.message==WM_CLOSE){fcOpen=false;PostMessageW(game,WM_CLOSE,0,0);break;}if(msg.message==WM_TIMER)continue;TranslateMessage(&msg);DispatchMessageW(&msg);}
 fcOpen=false;ShowSearch(false);fcComposing=false;if(enableIme)enableIme(game,oldIme);if(fcReturnWait){fcReturnWait=false;FCReplayReturn("map",FC_IN_WAIT);}if(!fcCover)ShowWindow(fcWindow,SW_HIDE);ReleaseCapture();FCDrainInput();SetFocus(game);InvalidateRect(game,nullptr,FALSE);FCFree(fcSceneShot);FCReadSave();if(fcLoading)*(int*)0x49467c=1;FCLog(fcLoading?"closed_jump":fcCover?"closed_cover":"closed_resume");if(quit)PostQuitMessage((int)msg.wParam);}

static WNDPROC fcPreviousProc=nullptr;
static LRESULT CALLBACK FCGameProc(HWND h,UINT m,WPARAM w,LPARAM l){MovieTraceParent(m,w,l);
 if(rkplayer::handle(h,m,w,l)||rkvoice::handle(h,m,w,l))return 0;
 if(m==WM_SETTEXT)return GameTitleText(h);
 if(m==WM_FCREOPEN){if(!fcOpen){fcCover=false;KillTimer(fcWindow,FC_COVER_TIMER);fcCoverText.clear();fcReplay=false;fcReplayStage=0;FCLog("replay_reopen");OpenFlowChart();}return 0;}
 if(fcCover&&!fcOpen&&((m>=WM_KEYFIRST&&m<=WM_KEYLAST)||(m>=WM_MOUSEFIRST&&m<=WM_MOUSELAST)))return 0;
 if(fcReplay&&fcReplayStage==2&&!fcOpen&&(m==WM_KEYDOWN||m==WM_KEYUP)&&w==VK_ESCAPE){if(m==WM_KEYDOWN&&!(l&(1L<<30)))FCReplayReturn("esc",FC_IN_WAIT);return 0;}
 if((m==WM_COMMAND&&LOWORD(w)==0x7e43)||((m==WM_KEYDOWN||m==WM_SYSKEYDOWN)&&w==VK_F11)){
  if(m==WM_COMMAND||!(l&(1L<<30))){if(fcOpen)fcOpen=false;else OpenFlowChart();}return 0;
 }
 if(m==WM_CLOSE||m==WM_QUERYENDSESSION)FCReadSave();
 if((fcOpen||blOpen)&&FCInputMessage(m))return 0;
 if(m==WM_MOUSEWHEEL&&blCloseTick&&GetTickCount64()-blCloseTick<300)return 0;   // d2dbacklog.inc: 닫은 휠의 꼬리가 글을 넘기지 않게
 return CallWindowProcA(fcPreviousProc,h,m,w,l);
}
static void FCSubclass(HWND h){if(!fcPreviousProc){auto old=(WNDPROC)SetWindowLongPtrA(h,GWLP_WNDPROC,(LONG_PTR)FCGameProc);if(old){fcPreviousProc=old;FCLog("window_connected");GameTitle(titleWant);FCLog("window_title set");SeedGenAttach(h);}}FCLoad();}
