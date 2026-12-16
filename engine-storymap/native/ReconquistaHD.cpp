#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <imm.h>
#pragma comment(lib,"imm32.lib")
#include <wincodec.h>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <algorithm>
#include <atomic>
#include <execution>
#include <numeric>
#include <thread>
#include <mutex>
#include <cwctype>
#include <cmath>
#include <climits>
#include <cstdlib>
#include <new>
#include <share.h>
#include <wrl/client.h>
#include <intrin.h>
#include <nmmintrin.h>

// Exact v9 x86 ABI; no script or save-file dimensions change.
struct Bitmap {int w,h,pitch,keep,format,unknown; Bitmap* mask; BITMAPINFO* info; RGBQUAD* palette; unsigned char* pixels; HBITMAP handle; void* prev; void* next;};
static_assert(sizeof(Bitmap)==52,"engine bitmap ABI");
struct Box {int x,y,w,h;};
struct View {int x,y,w,h;};
static View Viewport(HWND hwnd);
static bool AutoOn();
static int autoRate=1;
static const int SIGN_X=637,SIGN_Y=440,SIGN_W=106,SIGN_H=16;
// RECON_OFF=a,b,... turns single stutter fixes off, for side-by-side timing in one build: crc (fingerprint), pool (buffer
// reuse), trash (background frees), blank (no upscale before an overwrite), reuse (same picture handed back), par (row
// bands for upscales and copies), async (background decode), defer (the screen batch); alt (timing only: no other-quality
// copies at all, so the CG/menu quality switch does nothing), ahead (reading pictures ahead), cover (skipping screen draws
// a later Copy covers), sparse (sparse masks), gpu (GPU D3D11 compositor/presenter).
// Review fixes (12-04), each can be switched back off: viewhold (H1: the GPU batch also holds its views), lossfix (H2: on a
// lost device drop the canvas and every VRAM shadow, then draw through the CPU path), cardlines (story map scene cards keep
// their two summary lines), cancelfree (a decode cancelled after it finished is freed), plate4k (name plates get 4x art again),
// recycleflush (H6: flush the queued GPU draws before a shadow's texture goes back to the pool), redrawlost (A2: repaint the
// story map after its D2D target was lost), iconcolor (A4: view-switch icon back to purple over red).
// Review fix (12-04 2nd): stage2ui (pictures really loaded during a jump's fast stage keep their 4x work for what they are drawn
// into there, so the text box, its buttons and side panel composed then are not left 1x at arrival).
// 12-10: native (the CG choice's 네이티브: the GPU compositor carries no picture/text flag and Present stays Fant, so 네이티브
// shows as 원본).
// 12-10: freeall (the engine's free-every-unkept-picture at a script restart — a 흐름 jump — is not followed by the
// bookkeeping Free does, and Join no longer checks its picture is still in the engine's list).
enum {OFF_CRC=1,OFF_POOL=2,OFF_TRASH=4,OFF_BLANK=8,OFF_REUSE=16,OFF_PAR=32,OFF_ASYNC=64,OFF_DEFER=128,OFF_ALT=256,OFF_AHEAD=512,OFF_COVER=1024,OFF_SPARSE=2048,OFF_GPU=4096,
      OFF_VIEWHOLD=1u<<13,OFF_LOSSFIX=1u<<14,OFF_CARDLINES=1u<<15,OFF_CANCELFREE=1u<<16,OFF_PLATE4K=1u<<17,OFF_RECYCLEFLUSH=1u<<18,OFF_REDRAWLOST=1u<<19,OFF_ICONCOLOR=1u<<20,OFF_STAGE2UI=1u<<21,OFF_BACKLOGNAME=1u<<22,OFF_BACKLOGEXACT=1u<<23,OFF_NATIVE=1u<<24,OFF_FREEALL=1u<<25,OFF_SEEDJUMP=1u<<26,OFF_D2DBACKLOG=1u<<27,OFF_DWRITETEXT=1u<<28,OFF_MFMOVIE=1u<<29,OFF_LOADFIX=1u<<30};
// 1.4 6단계(설계 16절): cunny — 네이티브를 CuNNy NVL 업스케일러로(native_filter.inc). 끄면 12-10 의 선형 네이티브. 32비트의 마지막 칸이다:
// 다음 스위치부터는 mask 를 넓혀야 한다.
static constexpr unsigned OFF_CUNNY=1u<<31;
static bool Off(unsigned f){static const unsigned mask=[]{wchar_t v[1024]{};unsigned m=0;DWORD n=GetEnvironmentVariableW(L"RECON_OFF",v,1024);if(n>0&&n<1024){const wchar_t*names[]={L"crc",L"pool",L"trash",L"blank",L"reuse",L"par",L"async",L"defer",L"alt",L"ahead",L"cover",L"sparse",L"gpu",
   L"viewhold",L"lossfix",L"cardlines",L"cancelfree",L"plate4k",L"recycleflush",L"redrawlost",L"iconcolor",L"stage2ui",L"backlogname",L"backlogexact",L"native",L"freeall",L"seedjump",L"d2dbacklog",L"dwritetext",L"mfmovie",L"loadfix",L"cunny"};
  wchar_t*ctx=nullptr;for(wchar_t*t=wcstok_s(v,L", ;\t",&ctx);t;t=wcstok_s(nullptr,L", ;\t",&ctx))for(unsigned i=0;i<std::size(names);i++)if(!wcscmp(t,names[i]))m|=1u<<i;}return m;}();return (mask&f)!=0;}   // 1.4(14.8): 낱말 단위(쉼표·빈칸·세미콜론) — 예전 wcsstr 는 sparse 가 par 까지 껐다
static FILE* logFile=nullptr;static LARGE_INTEGER freq{};
static bool perf=false,probe=false,hitch=false;
static double pNearest=0,pDecode=0,pCompose=0;
static uint64_t hSpareHit=0,hSpareMiss=0,pfHits=0,pfUnused=0;static int pfAhead=0;
static LONGLONG Now(){LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart;}
static double Ms(LONGLONG t){return 1000.0*(Now()-t)/freq.QuadPart;}
static void LogFlush(){if(logFile&&(probe||perf||hitch))fflush(logFile);}
#include "gpu_engine.inc"
// blank: the 4x pixels (and the other-quality copy) are not filled yet; the caller overwrites all of them next.
// job: a worker is decoding its 4x art (LoadHD); Join waits for it before anything else touches the shadow.
struct DecodeJob;
struct Shadow {Bitmap b{},alternateBitmap{};Shadow*maskShadow=nullptr; BITMAPINFO info{}; std::vector<unsigned char> pixels,snapshot,alternate; GpuTex gMain,gAlt; bool hasAlt=false; uint64_t age=0,revision=0;Box dirty{};bool blank=false;DecodeJob*job=nullptr;};
static bool HasAlt(const Shadow*s){return s&&(gpuOn?s->hasAlt:!s->alternate.empty());}
static std::unordered_map<Bitmap*,std::unique_ptr<Shadow>> shadows;
static std::unordered_set<uint32_t> missing;
struct AssetTag {std::string name;uint64_t hash;bool hd=false;}; static std::unordered_map<Bitmap*,AssetTag> assets;   // hd: its shadow got the 4x art
// The asset check's hash of the low-res pixels, compared only within a run. Byte-wise FNV-1a took 3.3 ms for an 800x600
// RGB bitmap and a load ran it up to three times; CRC32C over 4-byte words in three lanes takes 0.1 ms (tools/membench).
static uint64_t Fingerprint(Bitmap*b){static const bool crc=[]{int r[4];__cpuid(r,1);return ((r[2]>>20)&1)!=0;}();int span=b->w*(b->format?1:3);uint64_t tail=1469598103934665603ull;
 if(!crc||Off(OFF_CRC)){for(int y=0;y<b->h;y++)for(int x=0;x<span;x++){tail^=b->pixels[y*b->pitch+x];tail*=1099511628211ull;}return tail;}   // no SSE4.2: the old hash
 uint32_t l0=~0u,l1=~1u,l2=~2u;for(int y=0;y<b->h;y++){const unsigned char*r=b->pixels+size_t(y)*b->pitch;int i=0;
  for(;i+12<=span;i+=12){uint32_t v[3];memcpy(v,r+i,12);l0=_mm_crc32_u32(l0,v[0]);l1=_mm_crc32_u32(l1,v[1]);l2=_mm_crc32_u32(l2,v[2]);}for(;i<span;i++){tail^=r[i];tail*=1099511628211ull;}}
 return tail^(uint64_t(l0)<<32|l1)^(uint64_t(l2)*0x9e3779b97f4a7c15ull);}
#include "cg_keys.inc"
#include "ui_keys.inc"
static bool hdPack=false;   // the 4K pictures are installed (the release's 고화질 묶음: hires or hires-jxl beside the DLL)
// RECON_TEST_NOPACK=1 (tests): as if the 묶음 were not there (hdPack false, its files and prefetch.bin not read); native-title still is.
static bool testNoPack=GetEnvironmentVariableW(L"RECON_TEST_NOPACK",nullptr,0)>0;
// cgNative (12-10): 네이티브 chosen — the 1x pictures scaled linearly at Present (GpuPresentFrame) while 원본 pictures are
// shown (no 4K swapped in); cg-quality.ini cg_native. NativeShown: what Present does now.
static bool cgNative=false;
static bool cg4k=true,cgDesired=true,cgPending=false,cgApplyFailed=false;static bool NativeShown(){return cgNative&&!(hdPack&&cg4k)&&!Off(OFF_NATIVE);}static unsigned cgRetries=0;static ULONGLONG cgRetryAt=0;static void QualityStatus();static int decoding=0;static uint64_t revisionClock=0;
// 12-15 (사용자 「실시간 업스케일링은 원래 4K가 없는 상황에서 보여줄려고 만든 것」, 「패치에 저거 하나 넣는거 정도는 상관없겠지」):
// the title's small text under the logo (about 11 px a letter at 1x) comes out of the upscaler with made-up strokes, and
// no scaler can read it back. The 본패치 ships that title's 4K picture in native-title\<key>.jxl (the 묶음's own file). Without
// the 묶음 it is the only picture with a 4K layer, and 실시간 업스케일링 shows the 4K layers (AltWant): the title is 4K and the
// rest the 1x pictures through the upscaler. cg4k is the layer shown (applied). A per-picture choice cannot work: every
// shadow a picture is drawn into keeps one shown and one other layer, swapped all together (12-15 test nf-nt-pack).
// With the 묶음 nothing changes (실시간 업스케일링 is for no 묶음; its native-title pictures are the 묶음's anyway).
static std::unordered_set<uint32_t> ntKeys;
static bool NtKey(uint32_t key){return ntKeys.count(key)!=0;}
static bool AltWant(){return hdPack?cgDesired:(cgNative&&!Off(OFF_NATIVE));}
namespace rkplayer { static void asset(uint32_t key); }
static bool RkDialogueCard(uint32_t k){
 switch(k){
  case 0x629d5d69u: case 0x253d27b9u: case 0xe4092fc7u: case 0xa3a95517u: case 0x883ca3a4u: case 0x19ee88b9u:
  case 0x00b8b616u: case 0x4718ccc6u: case 0x7a78e576u:
   return true;
  default: return false;
 }
}
static bool RkMenuCaption(uint32_t k){
 switch(k){
  case 0x0067ed46u: case 0x3017a687u: case 0x5cee30f5u: case 0x6a858b04u: case 0xc4e560a7u: case 0xce09df37u:
  case 0xef78b08cu: case 0xfe7994f6u:
   return true;
  default: return false;
 }
}
static bool RkEDAsset(uint32_t k){
 switch(k){
  case 0x0067ed46u: case 0x012b6e07u: case 0x014886aau: case 0x019ef2c1u: case 0x055a17beu: case 0x06e64b6bu:
  case 0x09a66b2au: case 0x0c3b0c76u: case 0x0c8e90b0u: case 0x0d46d595u: case 0x1043e52du: case 0x17afcdffu:
  case 0x21abffb0u: case 0x2da5ac8fu: case 0x2dcff1bdu: case 0x3017a687u: case 0x315b25c6u: case 0x31eeb900u:
  case 0x34c6429au: case 0x383a3e0eu: case 0x3b8662dbu: case 0x3caecf08u: case 0x3cfedb71u: case 0x408e749eu:
  case 0x414631bbu: case 0x42fa6d6eu: case 0x468b14d7u: case 0x4b2eea60u: case 0x4b6c0f73u: case 0x4c5653cau:
  case 0x4c8027a1u: case 0x5cee30f5u: case 0x5d8b4426u: case 0x606d0d84u: case 0x6a858b04u: case 0x6c635ebbu:
  case 0x71367a7au: case 0x71666e03u: case 0x764ec3d0u: case 0x7a8415eeu: case 0x7beb3d67u: case 0x7d683d3cu:
  case 0x7f9a44deu: case 0x8030dcd6u: case 0x807239c5u: case 0x83ce6510u: case 0x86e69e8au: case 0x870a806fu:
  case 0x89a6becbu: case 0x8a1ae21eu: case 0x8bd2a73bu: case 0x8e6b9ba7u: case 0x96d79783u: case 0xa45bf61bu:
  case 0xa73f8d1eu: case 0xab31de21u: case 0xb1d8c64bu: case 0xb30bb217u: case 0xb4c6977bu: case 0xb634ee99u:
  case 0xb77acbaeu: case 0xba3abda6u: case 0xba6aa9dfu: case 0xbb86b73au: case 0xbeae4ca0u: case 0xbef55141u:
  case 0xc146e45au: case 0xc46e1fc0u: case 0xc4e560a7u: case 0xc61a0630u: case 0xc7d24315u: case 0xc9cbe177u:
  case 0xca14550fu: case 0xca77bda2u: case 0xcdba98ceu: case 0xce06c41bu: case 0xce09df37u: case 0xdb1f3688u:
  case 0xdcf31e5au: case 0xe6f97f2au: case 0xeaf72c15u: case 0xef78b08cu: case 0xf0dab17eu: case 0xf366edabu:
  case 0xf4abc8c7u: case 0xf7179412u: case 0xf7f21cadu: case 0xf90e3670u: case 0xfab26aa5u: case 0xfbfc4f92u:
  case 0xfe7994f6u:
   return true;
  default: return false;
 }
}
static bool RkEDMask(uint32_t k){
 switch(k){
  case 0x014886aau: case 0x0d46d595u: case 0x1043e52du: case 0x17afcdffu: case 0x21abffb0u: case 0x2da5ac8fu:
  case 0x2dcff1bdu: case 0x3caecf08u: case 0x408e749eu: case 0x4b6c0f73u: case 0x4c8027a1u: case 0x5d8b4426u:
  case 0x606d0d84u: case 0x6a858b04u: case 0x6c635ebbu: case 0x71666e03u: case 0x7a8415eeu: case 0x7d683d3cu:
  case 0x8030dcd6u: case 0x8bd2a73bu: case 0x96d79783u: case 0xa73f8d1eu: case 0xab31de21u: case 0xb1d8c64bu:
  case 0xb634ee99u: case 0xba3abda6u: case 0xc61a0630u: case 0xca14550fu: case 0xdb1f3688u: case 0xdcf31e5au:
  case 0xe6f97f2au: case 0xeaf72c15u: case 0xef78b08cu: case 0xf7f21cadu: case 0xfbfc4f92u:
   return true;
  default: return false;
 }
}
static bool RkAnswer(uint32_t k){
 switch(k){
  case 0x09a66b2au: case 0x34c6429au: case 0x86e69e8au: case 0xbb86b73au: case 0xbef55141u: case 0xc146e45au:
   return true;
  default: return false;
 }
}
static bool IsCG(uint32_t key){if(RkAnswer(key)||RkMenuCaption(key)||RkDialogueCard(key))return false;return std::binary_search(std::begin(cgKeys),std::end(cgKeys),key)||std::binary_search(std::begin(uiKeys),std::end(uiKeys),key);}
static void Dirty(Shadow*s,Box r){if(!s||r.w<=0||r.h<=0)return;s->revision=++revisionClock;
 if(s->dirty.w<=0||s->dirty.h<=0)s->dirty=r;else{int x=std::min(s->dirty.x,r.x),y=std::min(s->dirty.y,r.y);s->dirty={x,y,std::max(s->dirty.x+s->dirty.w,r.x+r.w)-x,std::max(s->dirty.y+s->dirty.h,r.y+r.h)-y};}}
static bool LoadHD(Bitmap*,const char*,uint64_t);static void Join(Shadow*);static void JoinAll();static void ApplyCG();static void SettleFor(Shadow*);static void SettleAll();static bool Defer(char,Bitmap*,Bitmap*,Shadow*,Shadow*,const Box&,const Box&,int);static void FinishFrame();static void DeferInit();static void PrefetchStartupUI();static bool IsChronicleArt(Bitmap*);static void CoveredNoteBox(const Box&);   // defer.inc / prefetch.inc
static bool screenDrawn=false,chronicleSeen=false;   // something was drawn onto the screen page since the last present (copy and mask in Defer, alpha, transform)
static bool lastFrameDrew=false;
static int flowWarmStage=0;static ULONGLONG flowArriveTick=0;static uint64_t tick=0,used=0; static int nesting=0;
static wchar_t root[MAX_PATH]; static IWICImagingFactory* wic=nullptr;
static bool probeNative=false;static bool inputProbe=false;static bool configProbe=false;static HWND reviewButton=nullptr;static HFONT reviewFont=nullptr;static int reviewFontPixels=0;static const UINT REVIEW_BUTTON_ID=0x7e42;static bool reviewProbe=false;static bool reviewEnabled=false;static HMENU reviewMenu=nullptr;static const UINT REVIEW_ID=0x7e41;static bool forceStartupFullscreen=false,titleReady=false;static unsigned probeShots=0;static ULONGLONG probeTime=0;static bool initialized=false; static HWND game=nullptr; static HMENU oldMenu=nullptr; static LONG oldStyle=0; static RECT oldRect{}; static bool fullscreen=false;static bool displayConfigured=false;static RECT desired{};static HMONITOR probeMonitor=nullptr;
static uint64_t frames=0,loads=0,blits=0,fallbackPixels=0;
static std::unordered_map<const void*,uint64_t> perfMoved;   // perf: 1x pixels synced into each bitmap's 4x (defer.inc's layer dump)
static bool parity=false;static unsigned pPresent=0,pMode=0;   // RECON_PERF=1 also byte-checks the fast paths against the old ones (slow); =2 only times
static uint64_t hShadows=0;static int traceFrames=0;   // stutter profiler (hitch.inc, RECON_HITCH=1); traceFrames: trace the frames after one with many alpha blits
// RECON_HITCH_TRACE=1 (with the profiler): every blit and shadow made or dropped goes into this frame's buffer, and hitch.inc
// writes the buffer out only for a frame that turned out long and busy.
static bool traceRecord=false;static std::string traceBuffer;static unsigned traceLines=0;
static void TraceNote(const char*line){if(traceRecord){if(traceLines<1500){traceBuffer+=line;traceLines++;}}else if(logFile)fputs(line,logFile);}
// hitch.inc: the layer's work outside its decode/sync/compose timers (alternate copies, frees, engine load and blit time
// inside the hooks, shadow pairing, snapshots), so the profiler can split a long frame further.
static double hAltMs=0,hFreeMs=0,hLoadMs=0,hEngLoadMs=0,hHookMs=0,hEngBlitMs=0,hPairMs=0,hSnapMs=0;static uint64_t hAltMade=0,hAltDropped=0,hLoadReuse=0;
static double hDecodeDone=0,hNearestDone=0,hComposeDone=0;   // what the perf timers held when Present zeroed them (they are per present)
struct HitchTime {double&total;LONGLONG start;HitchTime(double&t):total(t),start(hitch?Now():0){}~HitchTime(){if(hitch)total+=Ms(start);}};
struct Timing {double& total;LONGLONG start;Timing(double&t):total(t),start(Now()){}~Timing(){if(perf)total+=Ms(start);}};
// perf only: what each 4x blit cost (kind, logical size), summarised in the next perf_present
struct BlitStat {char kind;int w,h;double ms;};static std::vector<BlitStat> blitStats;
struct BlitTiming {char kind;int w,h;LONGLONG start;BlitTiming(char k,int ww,int hh):kind(k),w(ww),h(hh),start(Now()){}~BlitTiming(){if(perf){double ms=Ms(start);pCompose+=ms;blitStats.push_back({kind,w,h,ms});}}};
static void PerfCommand(HWND,WPARAM);static void DumpVar(uint32_t);static void DumpElem(uint32_t,int,int);
#include "crashlog.inc"
#include "loadfix.inc"
static void Init(){if(initialized)return;initialized=true;CrashlogInstall();perf=GetEnvironmentVariableW(L"RECON_PERF",nullptr,0)>0;hitch=GetEnvironmentVariableW(L"RECON_HITCH",nullptr,0)>0;traceRecord=hitch&&GetEnvironmentVariableW(L"RECON_HITCH_TRACE",nullptr,0)>0;wchar_t probeValue[8];parity=perf&&!(GetEnvironmentVariableW(L"RECON_PERF",probeValue,8)>0&&probeValue[0]==L'2');probe=GetEnvironmentVariableW(L"RECON_HD_PROBE",probeValue,8)>0;probeNative=probe&&probeValue[0]==L'2';reviewProbe=probe&&GetEnvironmentVariableW(L"RECON_REVIEW_PROBE",probeValue,8)>0;inputProbe=probe&&GetEnvironmentVariableW(L"RECON_INPUT_PROBE",probeValue,8)>0;configProbe=probe&&GetEnvironmentVariableW(L"RECON_CONFIG_PROBE",probeValue,8)>0;forceStartupFullscreen=GetEnvironmentVariableW(L"RECON_HD_START_FULLSCREEN",probeValue,8)>0; GetModuleFileNameW(GetModuleHandleW(L"ReconquistaHD.dll"),root,MAX_PATH);wchar_t* p=wcsrchr(root,L'\\');if(p)*p=0;
 wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\hires-runtime.log",root);logFile=_wfsopen(path,L"w",_SH_DENYNO); QueryPerformanceFrequency(&freq);
 CoInitializeEx(nullptr,COINIT_MULTITHREADED);CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
 wchar_t reviewPath[MAX_PATH];swprintf_s(reviewPath,L"%s\\review-unlock.enabled",root);reviewEnabled=GetFileAttributesW(reviewPath)!=INVALID_FILE_ATTRIBUTES;
 swprintf_s(path,L"%s\\cg-quality.ini",root);cg4k=GetPrivateProfileIntW(L"graphics",L"cg_4k",1,path)!=0;cgDesired=cg4k;cgNative=GetPrivateProfileIntW(L"graphics",L"cg_native",0,path)!=0;
 for(auto dir:{L"hires-jxl",L"hires"}){swprintf_s(path,L"%s\\%s\\*",root,dir);WIN32_FIND_DATAW fd{};HANDLE h=FindFirstFileW(path,&fd);if(h==INVALID_HANDLE_VALUE)continue;do{if(!(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)){hdPack=true;break;}}while(FindNextFileW(h,&fd));FindClose(h);if(hdPack)break;}
 if(testNoPack)hdPack=false;
 {swprintf_s(path,L"%s\\native-title\\*.jxl",root);WIN32_FIND_DATAW fd{};HANDLE h=FindFirstFileW(path,&fd);if(h!=INVALID_HANDLE_VALUE){do{wchar_t*end=nullptr;unsigned long k=wcstoul(fd.cFileName,&end,16);
  if(!(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&end==fd.cFileName+8&&!_wcsicmp(end,L".jxl"))ntKeys.insert(uint32_t(k));}while(FindNextFileW(h,&fd));FindClose(h);}}
 if(!hdPack)cg4k=AltWant();
 GpuInit();DeferInit();PrefetchStartupUI();
 if(logFile){fprintf(logFile,"Reconquista HD v1-turbo logical=800x600 backing=3200x2400 dpi_aware=%d gpu=%d\n",IsProcessDPIAware(),int(gpuOn));fflush(logFile);}
 if(logFile&&(!ntKeys.empty()||testNoPack)){fprintf(logFile,"native_title files=%zu layer4k=%d pack=%d no_pack_test=%d\n",ntKeys.size(),int(cg4k),int(hdPack),int(testNoPack));fflush(logFile);}LoadfixLog();}
static Box Clip(Bitmap* b,Box r){int ex=std::min(b->w,r.x+std::max(0,r.w)),ey=std::min(b->h,r.y+std::max(0,r.h));r.x=std::max(0,r.x);r.y=std::max(0,r.y);r.w=std::max(0,ex-r.x);r.h=std::max(0,ey-r.y);return r;}
static bool Valid(Bitmap* b){return b&&b->pixels&&b->w>0&&b->h>0&&b->w<=8192&&b->h<=8192&&b->pitch>0&&uint64_t(b->w)*b->h<16000000;}
// 12-10: every picture the engine holds is on its list (head 0x56a6ac, linked by next; both of its frees unlink first).
static bool PictureLive(Bitmap* b){for(Bitmap*p=*(Bitmap**)0x56a6ac;p;p=(Bitmap*)p->next)if(p==b)return true;return false;}
static void Snapshot(Shadow* s,Bitmap* b,Box box){box=Clip(b,box);int ch=b->format?1:3;for(int y=box.y;y<box.y+box.h;y++)memcpy(s->snapshot.data()+y*b->pitch+box.x*ch,b->pixels+y*b->pitch+box.x*ch,box.w*ch);Dirty(s,box);}
// A low-res pixel becomes a 4x4 block. A run of pixels is widened into the block's first 4x row, and that span is copied
// to the other three rows and to the other-quality copy: the same bytes as writing each pixel 16 times, at a fraction of
// the cost (a fresh 800x600 shadow took 21-34 ms pixel by pixel, a scene change loads several).
static void Widen(unsigned char* d,const unsigned char* p,int n,int ch){
 if(ch==1){for(int i=0;i<n;i++)memset(d+i*4,p[i],4);return;}
 for(int i=0;i<n;i++,p+=3,d+=12){d[0]=d[3]=d[6]=d[9]=p[0];d[1]=d[4]=d[7]=d[10]=p[1];d[2]=d[5]=d[8]=d[11]=p[2];}}
static void NearestRun(Shadow*s,const unsigned char*p,int x,int y,int n,int ch){size_t span=size_t(n)*4*ch,at=size_t(x)*4*ch;auto d0=s->pixels.data()+size_t(y*4)*s->b.pitch+at;Widen(d0,p,n,ch);
 for(int yy=1;yy<4;yy++)memcpy(d0+size_t(yy)*s->b.pitch,d0,span);
 if(!s->alternate.empty())for(int yy=0;yy<4;yy++)memcpy(s->alternate.data()+size_t(y*4+yy)*s->b.pitch+at,d0,span);}
// perf only: the first 30 large syncs and 10 base fills also run the old pixel-by-pixel loops on copies; they must match.
static void NearestPixelwise(std::vector<unsigned char>&px,std::vector<unsigned char>&alt,std::vector<unsigned char>&snap,int pitch4,Bitmap*b,Box box,bool changedOnly){int ch=b->format?1:3;
 for(int y=box.y;y<box.y+box.h;y++)for(int x=box.x;x<box.x+box.w;x++){auto p=b->pixels+y*b->pitch+x*ch;auto q=snap.data()+y*b->pitch+x*ch;if(changedOnly&&memcmp(p,q,ch)==0)continue;
  for(int yy=0;yy<4;yy++){auto d=px.data()+(y*4+yy)*pitch4+x*4*ch;for(int xx=0;xx<4;xx++)memcpy(d+xx*ch,p,ch);if(!alt.empty()){auto a=alt.data()+(y*4+yy)*pitch4+x*4*ch;for(int xx=0;xx<4;xx++)memcpy(a+xx*ch,p,ch);}}memcpy(q,p,ch);}}
static int nearestParity=0,baseParity=0;
static void BandsRun(int bands,void(*fn)(void*,int),void*ctx);   // fn(ctx,0..bands-1) on the band workers (BandPool, below)
// Rows [ya,yb) of box: the changed runs (every pixel unless changedOnly) are upscaled and taken into the snapshot, and the
// extent of what changed is grown.
struct NearestBox {int x0=INT_MAX,x1=INT_MIN,y0=INT_MAX,y1=INT_MIN;uint64_t moved=0;};
static void NearestRows(Shadow*s,Bitmap*b,Box box,int ch,bool changedOnly,int ya,int yb,NearestBox&e){
 for(int y=ya;y<yb;y++){auto row=b->pixels+size_t(y)*b->pitch+box.x*ch;auto previous=s->snapshot.data()+size_t(y)*b->pitch+box.x*ch;
  if(changedOnly&&memcmp(row,previous,size_t(box.w)*ch)==0)continue;
  for(int x=box.x,end=box.x+box.w;x<end;){auto p=row+size_t(x-box.x)*ch;auto q=previous+size_t(x-box.x)*ch;if(changedOnly&&memcmp(p,q,ch)==0){x++;continue;}
   int n=1;if(changedOnly)while(x+n<end&&memcmp(p+n*ch,q+n*ch,ch))n++;else n=end-x;   // the run of changed pixels
   NearestRun(s,p,x,y,n,ch);memcpy(q,p,size_t(n)*ch);e.x0=std::min(e.x0,x);e.x1=std::max(e.x1,x+n);e.y0=std::min(e.y0,y);e.y1=std::max(e.y1,y+1);if(changedOnly)e.moved+=n;x+=n;}}}
struct NearestJob {Shadow*s;Bitmap*b;Box box;int ch;bool changedOnly;int ya,bands;NearestBox part[32];};
static void NearestBand(void*p,int k){auto&j=*(NearestJob*)p;int rows=j.box.y+j.box.h-j.ya;NearestRows(j.s,j.b,j.box,j.ch,j.changedOnly,j.ya+MulDiv(rows,k,j.bands),j.ya+MulDiv(rows,k+1,j.bands),j.part[k]);}
static void Nearest(Shadow* s,Bitmap* b,Box box,bool changedOnly){Timing timer(pNearest);box=Clip(b,box);int ch=b->format?1:3;
 if(gpuOn){
  if(box.w<=0||box.h<=0)return;
  if(!changedOnly){
   if(!GpuEnsureWritable(s->gMain,s->b.w,s->b.h,b->format,!s->blank&&(box.w<b->w||box.h<b->h)))return;
   GpuUpscale1xRect(s->gMain,b,box);
   if(s->hasAlt&&GpuEnsureWritable(s->gAlt,s->b.w,s->b.h,b->format,!s->blank&&(box.w<b->w||box.h<b->h)))GpuUpscale1xRect(s->gAlt,b,box);
   for(int y=box.y;y<box.y+box.h;y++)memcpy(s->snapshot.data()+size_t(y)*b->pitch+size_t(box.x)*ch,b->pixels+size_t(y)*b->pitch+size_t(box.x)*ch,size_t(box.w)*ch);
   Dirty(s,box);return;
  }
  int ya=box.y,yend=box.y+box.h;
  while(ya<yend&&!memcmp(b->pixels+size_t(ya)*b->pitch+size_t(box.x)*ch,s->snapshot.data()+size_t(ya)*b->pitch+size_t(box.x)*ch,size_t(box.w)*ch))ya++;
  if(ya>=yend)return;
  std::vector<Box> runs;runs.reserve(64);
  int x0=INT_MAX,x1=INT_MIN,y0=ya,y1=ya;uint64_t moved=0;
  for(int y=ya;y<yend;y++){
   auto row=b->pixels+size_t(y)*b->pitch+size_t(box.x)*ch;
   auto prev=s->snapshot.data()+size_t(y)*b->pitch+size_t(box.x)*ch;
   if(!memcmp(row,prev,size_t(box.w)*ch))continue;
   for(int x=box.x,end=box.x+box.w;x<end;){
    auto p=row+size_t(x-box.x)*ch;auto q=prev+size_t(x-box.x)*ch;
    if(!memcmp(p,q,ch)){x++;continue;}
    int n=1;while(x+n<end&&memcmp(p+size_t(n)*ch,q+size_t(n)*ch,ch))n++;
    memcpy(q,p,size_t(n)*ch);
    x0=std::min(x0,x);x1=std::max(x1,x+n);y1=y+1;moved+=uint64_t(n);
    if(!runs.empty()&&runs.back().x==x&&runs.back().w==n&&runs.back().y+runs.back().h==y)runs.back().h++;
    else runs.push_back({x,y,n,1});
    x+=n;
   }
  }
  if(!runs.empty()){
   if(GpuEnsureWritable(s->gMain,s->b.w,s->b.h,b->format,!s->blank)){
    GpuTex* altPtr=nullptr;if(s->hasAlt&&GpuEnsureWritable(s->gAlt,s->b.w,s->b.h,b->format,!s->blank))altPtr=&s->gAlt;
    GpuUpscale1xRuns(s->gMain,altPtr,b,runs,{x0,y0,x1-x0,y1-y0});
   }
   fallbackPixels+=moved;if(perf&&moved)perfMoved[b]+=moved;Dirty(s,{x0,y0,x1-x0,y1-y0});
  }
  return;
 }
 std::vector<unsigned char> rp,ra,rs;bool check=parity&&logFile&&nearestParity<30&&box.w*box.h>=20000;
 if(check){SettleFor(s);rp=s->pixels;ra=s->alternate;rs=s->snapshot;NearestPixelwise(rp,ra,rs,s->b.pitch,b,box,changedOnly);}
 int ya=box.y,yend=box.y+box.h;   // nothing is written above the first changed row; queued 4x blits on s go before it
 if(changedOnly)while(ya<yend&&!memcmp(b->pixels+size_t(ya)*b->pitch+box.x*ch,s->snapshot.data()+size_t(ya)*b->pitch+box.x*ch,size_t(box.w)*ch))ya++;
 NearestBox e;if(ya<yend){SettleFor(s);
  // A large fill is cut into row bands: a sprite change makes and frees several 800x600 work pages a frame, and each new
  // page is a 23 MB fill (~5 ms on one core). Only when at least 128 rows change: banding the many small syncs as well
  // kept the band workers awake and spinning beside the game thread (matrix m: twice the long frames).
  int rows=yend-ya;if(changedOnly){rows=0;for(int y=ya;y<yend&&rows<128;y++)rows+=memcmp(b->pixels+size_t(y)*b->pitch+box.x*ch,s->snapshot.data()+size_t(y)*b->pitch+box.x*ch,size_t(box.w)*ch)!=0;}
  int bands=Off(OFF_PAR)||rows<128?1:int(std::min<int64_t>({int64_t(yend-ya)*box.w/16384,(yend-ya)/8,32}));
  if(bands>=2){NearestJob j{s,b,box,ch,changedOnly,ya,bands};BandsRun(bands,NearestBand,&j);
   for(int k=0;k<bands;k++){auto&q=j.part[k];e.x0=std::min(e.x0,q.x0);e.x1=std::max(e.x1,q.x1);e.y0=std::min(e.y0,q.y0);e.y1=std::max(e.y1,q.y1);e.moved+=q.moved;}}
  else NearestRows(s,b,box,ch,changedOnly,ya,yend,e);}
 fallbackPixels+=e.moved;if(perf&&e.moved)perfMoved[b]+=e.moved;if(e.x0<e.x1)Dirty(s,{e.x0,e.y0,e.x1-e.x0,e.y1-e.y0});
 if(check){nearestParity++;fprintf(logFile,"perf_nearest_parity n=%d size=%dx%d changed_only=%d equal=%d\n",nearestParity,box.w,box.h,changedOnly,rp==s->pixels&&ra==s->alternate&&rs==s->snapshot);fflush(logFile);}
}
// 4x buffers that ForgetShadow, DropAlternate and the decode cache let go wait here (exact sizes, up to 192 MB) for the
// next one of that size: a fresh 23 MB buffer cost 7.5 ms in page faults and zero fill, a fresh copy 8.5 ms, against 1.2
// and 1.8 ms reused (tools/membench), and a scene change lets go of and makes several. Past the limit they are freed on a
// background thread.
static std::vector<std::vector<unsigned char>> spare;static size_t spareBytes=0;
static SRWLOCK trashLock=SRWLOCK_INIT;static std::vector<std::vector<unsigned char>> trash;static HANDLE trashEvent=nullptr;
static void Discard(std::vector<unsigned char>&v){if(v.capacity()<(4u<<20)||Off(OFF_TRASH)){std::vector<unsigned char>().swap(v);return;}
 if(!trashEvent){trashEvent=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!trashEvent){std::vector<unsigned char>().swap(v);return;}
  std::thread([]{SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);for(;;){WaitForSingleObject(trashEvent,INFINITE);std::vector<std::vector<unsigned char>> mine;AcquireSRWLockExclusive(&trashLock);mine.swap(trash);ReleaseSRWLockExclusive(&trashLock);}}).detach();}
 AcquireSRWLockExclusive(&trashLock);trash.emplace_back();trash.back().swap(v);ReleaseSRWLockExclusive(&trashLock);SetEvent(trashEvent);}
// A big copy (an other-quality copy, a cached decode: 23 MB, 1.8 ms on one core) in eight parts on the band workers.
static void ParallelCopy(unsigned char*d,const unsigned char*s,size_t n){if(n<(4u<<20)||Off(OFF_PAR)){memcpy(d,s,n);return;}struct Job{unsigned char*d;const unsigned char*s;size_t n;} j{d,s,n};
 BandsRun(8,[](void*p,int k){auto&j=*(Job*)p;size_t a=size_t(uint64_t(j.n)*k/8),e=size_t(uint64_t(j.n)*(k+1)/8);memcpy(j.d+a,j.s+a,e-a);},&j);}
static void Recycle(std::vector<unsigned char>&v){if(v.empty())return;if(!Off(OFF_POOL)&&v.size()>=(1u<<20)&&spareBytes+v.size()<=(192ull<<20)){spareBytes+=v.size();spare.emplace_back();spare.back().swap(v);}else Discard(v);}
// v (empty) becomes an n-byte buffer whose old contents are left as they are: the caller overwrites all of it.
static void Reuse(std::vector<unsigned char>&v,size_t n){for(size_t i=spare.size();i-->0;)if(spare[i].size()==n){spareBytes-=n;v.swap(spare[i]);spare.erase(spare.begin()+i);hSpareHit++;return;}hSpareMiss++;v.resize(n);}
static void CancelDecode(DecodeJob*j);
static void ForgetShadow(Bitmap*b){auto it=shadows.find(b);if(it==shadows.end())return;auto*victim=it->second.get();if(victim->job){if(gpuOn){CancelDecode(victim->job);victim->job=nullptr;}else Join(victim);}SettleFor(victim);if(hitch&&logFile){char note[128];sprintf_s(note,"shadow_gone %p %dx%d fmt=%d alt=%d\n",(void*)b,b->w,b->h,b->format,int(HasAlt(victim)));TraceNote(note);}for(auto&v:shadows)if(v.second->maskShadow==victim){v.second->maskShadow=nullptr;v.second->b.mask=nullptr;v.second->alternateBitmap.mask=nullptr;}if(gpuOn){if(!gpuBatch.empty())GpuFlush();GpuRecycleTex(victim->gMain);GpuRecycleTex(victim->gAlt);}used-=victim->pixels.size()+victim->snapshot.size()+victim->alternate.size();Recycle(victim->pixels);Recycle(victim->alternate);shadows.erase(it);}
// blank: the caller overwrites every 4x pixel next (a whole-picture decode, a Copy over all of a new bitmap), so the
// low-res picture is not upscaled first; only the snapshot is taken.
static Shadow* Get(Bitmap* b,Box box,bool create,bool useMask=false,bool blank=false){if(flowWarmStage==2)return nullptr;if(blank&&Off(OFF_BLANK))blank=false;if(!Valid(b))return nullptr;auto it=shadows.find(b);if(it!=shadows.end()){auto*s=it->second.get();if(s->job)Join(s);if(s->b.w!=b->w*4||s->b.h!=b->h*4||s->b.format!=b->format||s->snapshot.size()!=size_t(b->pitch)*b->h){if(logFile){fprintf(logFile,"shadow_recreated new=%d,%d,%d\n",b->w,b->h,b->format);LogFlush();}ForgetShadow(b);it=shadows.end();}}Shadow* s=nullptr;bool created=false;
 if(it==shadows.end()){if(!create)return nullptr;size_t pitch=((b->w*4*(b->format?1:3)+3)&~3);size_t n=pitch*b->h*4;
  if(!gpuOn&&(n>512ull*1024*1024||used+n+size_t(b->pitch)*b->h>1400ull*1024*1024)){if(logFile){fprintf(logFile,"shadow_limit used=%llu needed=%llu count=%u\n",used,uint64_t(n),unsigned(shadows.size()));fflush(logFile);}return nullptr;}
  auto u=std::make_unique<Shadow>();s=u.get();s->b=*b;s->b.w*=4;s->b.h*=4;s->b.pitch=int(pitch);uint64_t hit0=hSpareHit;
  s->snapshot.resize(size_t(b->pitch)*b->h);
  if(gpuOn){
   s->b.pixels=nullptr;s->b.handle=nullptr;s->b.prev=s->b.next=nullptr;
   s->info.bmiHeader={sizeof(BITMAPINFOHEADER),s->b.w,-s->b.h,1,WORD(b->format?8:24),BI_RGB,DWORD(n),0,0,0,0};s->b.info=&s->info;
   if(blank){memcpy(s->snapshot.data(),b->pixels,s->snapshot.size());s->blank=true;Dirty(s,{0,0,b->w,b->h});}
   else{s->gMain=GpuAllocRT(s->b.w,s->b.h,b->format?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_B8G8R8A8_UNORM);if(!s->gMain.Valid())return nullptr;Nearest(s,b,{0,0,b->w,b->h},false);}
   used+=s->snapshot.size();
  }else{
   Reuse(s->pixels,n);s->b.pixels=s->pixels.data();s->b.handle=nullptr;s->b.prev=s->b.next=nullptr;
   s->info.bmiHeader={sizeof(BITMAPINFOHEADER),s->b.w,-s->b.h,1,WORD(b->format?8:24),BI_RGB,DWORD(n),0,0,0,0};s->b.info=&s->info;
   if(blank){memcpy(s->snapshot.data(),b->pixels,s->snapshot.size());s->blank=true;Dirty(s,{0,0,b->w,b->h});}else Nearest(s,b,{0,0,b->w,b->h},false);
   used+=n+s->snapshot.size();
  }
  if(hitch&&logFile){auto tag=assets.find(b);char note[384];sprintf_s(note,"shadow_new %p %dx%d fmt=%d blank=%d reused=%d name=%.200s\n",(void*)b,b->w,b->h,b->format,blank,hSpareHit!=hit0,tag!=assets.end()?tag->second.name.c_str():"");TraceNote(note);}
  shadows[b]=std::move(u);created=true;hShadows++;
 }else{s=it->second.get();if(s->b.w!=b->w*4||s->b.h!=b->h*4||s->b.format!=b->format||s->snapshot.size()!=size_t(b->pitch)*b->h){if(logFile){fprintf(logFile,"shadow_mismatch old=%d,%d,%d new=%d,%d,%d ptr=%p\n",s->b.w,s->b.h,s->b.format,b->w*4,b->h*4,b->format,b);fflush(logFile);}return nullptr;}if(blank){SettleFor(s);memcpy(s->snapshot.data(),b->pixels,s->snapshot.size());s->blank=true;Dirty(s,{0,0,b->w,b->h});}else Nearest(s,b,box,true);}
 // The engine attaches a fresh matte after its named-image loader returns.
 // Cached RGB records may still contain the previous matte during decoding.
 if(created&&!decoding){auto tag=assets.find(b);uint64_t fp=0;if(tag!=assets.end()&&(fp=Fingerprint(b))==tag->second.hash){std::string name=tag->second.name;LoadHD(b,name.c_str(),fp);if(s->job)Join(s);}}   // the caller draws with it now
 s->age=++tick;s->b.palette=b->palette;s->b.mask=nullptr;s->maskShadow=nullptr;if(!decoding&&useMask&&b->mask&&b->mask!=b){auto m=Get(b->mask,box,true);if(m){s->b.mask=&m->b;s->maskShadow=m;}else return nullptr;}return s;}
static uint32_t Key(const char* name){wchar_t w[512];char raw[1024];if(!MultiByteToWideChar(932,0,name,-1,w,512))return 0;wchar_t* p=w;for(wchar_t* t=w;*t;t++)if(*t==L'\\'||*t==L'/')p=t+1;for(wchar_t* t=p;*t;t++)*t=(wchar_t)towlower(*t);if(!wcschr(p,L'.'))wcscat_s(w,512,L".rct");int n=WideCharToMultiByte(932,0,p,-1,raw,1024,nullptr,nullptr);if(n<=0)return 0;uint32_t crc=~0u;for(int i=0;i<n-1;i++){crc^=(unsigned char)raw[i];for(int k=0;k<8;k++)crc=(crc>>1)^(0xedb88320u&-(int)(crc&1));}uint32_t key=~crc;for(auto&a:uiAliases)if(key==a[0])return a[1];return key;}
static void EnsureAlternate(Shadow*s){
 if(gpuOn){
  if(!s->hasAlt){
   HitchTime ht(hAltMs);hAltMade++;
   if(!s->blank&&s->gMain.Valid()){
    if(s->gMain.shared)s->gAlt=s->gMain;
    else{s->gAlt=GpuCloneToRT(s->gMain);if(!s->gAlt.Valid())throw std::bad_alloc();}
   }
   s->hasAlt=true;
  }
  if(s->maskShadow)EnsureAlternate(s->maskShadow);
  return;
 }
 if(s->alternate.empty()){HitchTime ht(hAltMs);hAltMade++;SettleFor(s);if(used+s->pixels.size()>1400ull*1024*1024)throw std::bad_alloc();Reuse(s->alternate,s->pixels.size());if(!s->blank)ParallelCopy(s->alternate.data(),s->pixels.data(),s->pixels.size());used+=s->alternate.size();}if(s->maskShadow)EnsureAlternate(s->maskShadow);}
static void DropAlternate(Shadow*s){HitchTime ht(hAltMs);hAltDropped++;if(gpuOn){if(s->hasAlt){if(!gpuBatch.empty())GpuFlush();GpuRecycleTex(s->gAlt);s->hasAlt=false;}return;}SettleFor(s);used-=s->alternate.size();Recycle(s->alternate);}
// A shadow taken blank whose overwrite did not happen (a failed decode, no memory for the other-quality copy) gets the
// low-res picture upscaled after all.
static bool Fits(const Shadow*s,const Bitmap*b){return s->b.w==b->w*4&&s->b.h==b->h*4&&s->b.format==b->format;}   // 11-21: the engine can reuse a bitmap at another size while its decode is still out
static void Unblank(Shadow*s,Bitmap*b){if(s&&s->blank){s->blank=false;if(Fits(s,b))Nearest(s,b,{0,0,b->w,b->h},false);}}
static Bitmap AltBitmap(Shadow*s){s->alternateBitmap=s->b;if(!s->alternate.empty())s->alternateBitmap.pixels=s->alternate.data();if(s->maskShadow){AltBitmap(s->maskShadow);s->alternateBitmap.mask=&s->maskShadow->alternateBitmap;}return s->alternateBitmap;}
static void BasePixels(Shadow*s,Bitmap*b,std::vector<unsigned char>&out){if(!Fits(s,b)||out.size()<size_t(b->h)*4*s->b.pitch){if(logFile){fprintf(logFile,"base_pixels_stale bitmap=%dx%d shadow=%dx%d out=%zu\n",b->w,b->h,s->b.w,s->b.h,out.size());fflush(logFile);}return;}int ch=b->format?1:3;size_t span=size_t(b->w)*4*ch;
 std::vector<unsigned char> ref;bool check=parity&&logFile&&baseParity<10;if(check){ref=out;for(int y=0;y<b->h;y++)for(int x=0;x<b->w;x++){auto p=b->pixels+y*b->pitch+x*ch;for(int yy=0;yy<4;yy++){auto d=ref.data()+(y*4+yy)*s->b.pitch+x*4*ch;for(int xx=0;xx<4;xx++)memcpy(d+xx*ch,p,ch);}}}
 struct Job{Shadow*s;Bitmap*b;unsigned char*out;int ch;size_t span;int bands;} j{s,b,out.data(),ch,span,Off(OFF_PAR)||b->h<128?1:std::clamp(b->h/16,1,32)};   // row bands, like Nearest
 BandsRun(j.bands,[](void*p,int k){auto&j=*(Job*)p;for(int y=MulDiv(j.b->h,k,j.bands),y1=MulDiv(j.b->h,k+1,j.bands);y<y1;y++){auto d0=j.out+size_t(y*4)*j.s->b.pitch;
  Widen(d0,j.b->pixels+size_t(y)*j.b->pitch,j.b->w,j.ch);for(int yy=1;yy<4;yy++)memcpy(d0+size_t(yy)*j.s->b.pitch,d0,j.span);}},&j);
 if(check){baseParity++;fprintf(logFile,"perf_base_parity n=%d size=%dx%d equal=%d\n",baseParity,b->w,b->h,ref==out);fflush(logFile);}}
#include "artfile.inc"
static void HitchMemory();   // hitch.inc: the 32-bit address space next to the layer's own buffers (defined after the decode cache)
#include "hitch.inc"
// Decoded 4x art by asset key. Scene changes reload the same backgrounds and sprites over and over (one short test
// reloaded one background five times) and each PNG decode took 5-54 ms; the file never changes during a run, so the bytes
// are the decoder's own. The least recently used entry goes first past 256 MB.
struct Decoded {int w=0,h=0,format=0;std::vector<unsigned char> pixels;uint64_t used=0;bool ahead=false;};   // ahead: read ahead (prefetch.inc), not asked for yet
static std::unordered_map<uint32_t,Decoded> decodedArt;static size_t decodedBytes=0;static uint64_t decodedTick=0;
static const Decoded* CachedArt(uint32_t key,int w,int h,int format){auto it=decodedArt.find(key);if(it==decodedArt.end()||it->second.w!=w||it->second.h!=h||it->second.format!=format)return nullptr;if(it->second.ahead){it->second.ahead=false;pfHits++;pfAhead--;}it->second.used=++decodedTick;return &it->second;}
static bool CacheRoom(uint32_t key,size_t n){const size_t limit=256ull<<20;if(n>limit/4)return false;
 if(auto old=decodedArt.find(key);old!=decodedArt.end()){decodedBytes-=old->second.pixels.size();pfUnused+=old->second.ahead;pfAhead-=old->second.ahead;Recycle(old->second.pixels);decodedArt.erase(old);}
 while(decodedBytes+n>limit&&!decodedArt.empty()){auto lru=std::min_element(decodedArt.begin(),decodedArt.end(),[](const auto&a,const auto&c){return a.second.used<c.second.used;});decodedBytes-=lru->second.pixels.size();pfUnused+=lru->second.ahead;pfAhead-=lru->second.ahead;Recycle(lru->second.pixels);decodedArt.erase(lru);}
 return true;}
static void KeepArt(uint32_t key,int w,int h,int format,const std::vector<unsigned char>&px){if(!CacheRoom(key,px.size()))return;
 try{Decoded e;e.w=w;e.h=h;e.format=format;Reuse(e.pixels,px.size());ParallelCopy(e.pixels.data(),px.data(),px.size());e.used=++decodedTick;decodedBytes+=px.size();decodedArt.emplace(key,std::move(e));}catch(const std::bad_alloc&){}}
// a picture read ahead goes into the cache as it is (no copy)
static void KeepAhead(uint32_t key,int w,int h,int format,std::vector<unsigned char>&px){if(!CacheRoom(key,px.size()))return;
 try{Decoded e;e.w=w;e.h=h;e.format=format;e.pixels.swap(px);e.used=++decodedTick;e.ahead=true;size_t n=e.pixels.size();decodedArt.emplace(key,std::move(e));decodedBytes+=n;pfAhead++;}catch(const std::bad_alloc&){}}
static void HitchMemory(){if(!logFile)return;PROCESS_MEMORY_COUNTERS_EX pm{};pm.cb=sizeof(pm);K32GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&pm,sizeof(pm));size_t largest=0,freeTotal=0;MEMORY_BASIC_INFORMATION mi{};
 for(uintptr_t a=0x10000;VirtualQuery((void*)a,&mi,sizeof(mi))==sizeof(mi);){if(mi.State==MEM_FREE){freeTotal+=mi.RegionSize;largest=std::max(largest,size_t(mi.RegionSize));}uintptr_t next=uintptr_t(mi.BaseAddress)+mi.RegionSize;if(next<=a)break;a=next;}
 fprintf(logFile,"hitch_memory private_mb=%u free_mb=%u largest_free_mb=%u shadows_mb=%u spare_mb=%u decoded_mb=%u gpu_mb=%u\n",unsigned(pm.PrivateUsage>>20),unsigned(freeTotal>>20),unsigned(largest>>20),unsigned(used>>20),unsigned(spareBytes>>20),unsigned(decodedBytes>>20),unsigned(gpuArtBytes>>20));}
#include "prefetch.inc"
// ------------------------------------------------------------------------------------------------ decoding off the game thread (Turbo Parallel GPU Workers)
static bool AuthoredGlyphMask(uint32_t key){if(RkEDMask(key))return true;switch(key){case 0xb97b5455u:case 0xe07abd81u:case 0xfedb2e85u:case 0x66eecf2fu:case 0xc3bb0735u:case 0xadb21c8au:case 0x719bdb25u:case 0xb0b72c32u:case 0x4cfbf295u:case 0x7bebff97u:case 0x0b5b8845u:case 0xfd7f8d39u:case 0x363ba1f5u:case 0x36235e9cu:case 0xb46b3624u:case 0xc775ec49u:case 0xdff71c66u:case 0xc1be3669u:case 0xf2186fcbu:case 0x69de5283u:case 0x8eddee56u:case 0x22ce5072u:return true;default:return false;}}
static void ClipMaskToBaseBuf(unsigned char*dst,int w4,int h4,int dstPitch,const unsigned char*m1,int w1,int h1,int p1,uint32_t key){
 if(AuthoredGlyphMask(key)||!dst||!m1||w4!=w1*4||h4!=h1*4)return;
 for(int y=0;y<h1;y++){const unsigned char*r1=m1+size_t(y)*p1;
  for(int x=0;x<w1;x++){if(r1[x]!=255)continue;for(int k=0;k<4;k++)memset(dst+size_t(y*4+k)*dstPitch+size_t(x)*4,255,4);}}
}
static void ClipMaskToBase(Shadow*s,Bitmap*b,uint32_t key){if(!b->format||s->pixels.empty())return;ClipMaskToBaseBuf(s->pixels.data(),s->b.w,s->b.h,s->b.pitch,b->pixels,b->w,b->h,b->pitch,key);}

struct DecodeJob {Shadow*s=nullptr;Bitmap*b=nullptr;uint32_t key=0;int w=0,h=0,format=0,pitch=0;bool selectable=false,jxl=false,png=false,jxlFailed=false,toGpu=false;
 wchar_t path[MAX_PATH]{},jpath[MAX_PATH]{};unsigned char*target=nullptr;size_t size=0;HRESULT hr=E_PENDING;const char*src="";double ms=0;LONGLONG submitted=0;HANDLE done=nullptr;
 bool patch=false,baseReady=false,ppng=false,pjxl=false;uint32_t baseKey=0;Box box{};wchar_t ppath[MAX_PATH]{},pjpath[MAX_PATH]{};std::vector<unsigned char> basePixels;
 GpuTex gpuTex,gpuBase;std::vector<unsigned char> mask1x,patchBuf;int mask1xPitch=0;UINT patchPitch=0;DXGI_FORMAT patchFmt=DXGI_FORMAT_UNKNOWN;
 std::atomic<bool> cancelled{false};};
static SRWLOCK decodeLock=SRWLOCK_INIT;static CONDITION_VARIABLE decodeWake=CONDITION_VARIABLE_INIT;static std::vector<DecodeJob*> decodeQueue;static int decodeWorkers=0;

static uint64_t hCancelFreed=0,hCancelFreedLogged=0;
static void CancelDecode(DecodeJob*j){
 if(!j)return;
 AcquireSRWLockExclusive(&decodeLock);
 auto it=std::find(decodeQueue.begin(),decodeQueue.end(),j);
 if(it!=decodeQueue.end()){
  decodeQueue.erase(it);
  ReleaseSRWLockExclusive(&decodeLock);
  decodeActive.fetch_sub(1,std::memory_order_relaxed);
  if(j->done)CloseHandle(j->done);
  delete j;
  return;
 }
 // Review fix (B4): a worker that already finished set the event under this lock and never looks at the job again, so marking
 // it cancelled left the job, its event and its 4x texture (up to ~30 MB of VRAM) with no owner. Free it here instead.
 // RECON_OFF=cancelfree keeps the old leak.
 if(!Off(OFF_CANCELFREE)&&j->done&&WaitForSingleObject(j->done,0)==WAIT_OBJECT_0){ReleaseSRWLockExclusive(&decodeLock);hCancelFreed++;CloseHandle(j->done);delete j;return;}
 j->s=nullptr;j->b=nullptr;j->cancelled.store(true,std::memory_order_release);
 ReleaseSRWLockExclusive(&decodeLock);
}

static void DecodeRun(DecodeJob&j,void*runner){LONGLONG t=Now();HRESULT hr=E_FAIL;
 if(j.toGpu){
  auto decodeGpu=[&](bool jx,bool png,const wchar_t*jp,const wchar_t*pp,int w,int h,std::vector<unsigned char>&buf,UINT&rowBytes,DXGI_FORMAT&outFmt,bool&failed)->HRESULT{
   if(j.cancelled.load(std::memory_order_acquire))return E_ABORT;
   HRESULT r=E_FAIL;int ch=j.format?1:4;rowBytes=UINT(size_t(w)*ch);
   try{buf.resize(size_t(rowBytes)*size_t(h));}catch(const std::bad_alloc&){return E_OUTOFMEMORY;}
   if(jx){
    JxlArt art;
    if(art.Open(jp,w,h,ch,runner?JxlThreadParallelRunner:nullptr,runner))r=art.FinishDirect(buf.data(),buf.size(),ch,0);
    if(SUCCEEDED(r)){outFmt=j.format?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM;j.src="jxl";}else failed=true;
   }
   if(FAILED(r)&&png){
    PngArt art;r=art.Open(pp,UINT(w),UINT(h),j.format,true);
    if(SUCCEEDED(r))r=art.CopyTo(buf.data(),int(rowBytes),buf.size());
    if(SUCCEEDED(r)){outFmt=j.format?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_B8G8R8A8_UNORM;j.src="png";}
   }
   return r;
  };
  if(!j.patch){
   std::vector<unsigned char> buf;UINT rowBytes=0;DXGI_FORMAT fmt=DXGI_FORMAT_UNKNOWN;
   hr=decodeGpu(j.jxl,j.png,j.jpath,j.path,j.w,j.h,buf,rowBytes,fmt,j.jxlFailed);
   if(SUCCEEDED(hr)&&!j.cancelled.load(std::memory_order_acquire)){
    if(j.format&&!j.mask1x.empty())ClipMaskToBaseBuf(buf.data(),j.w,j.h,int(rowBytes),j.mask1x.data(),j.w/4,j.h/4,j.mask1xPitch,j.key);
    j.gpuTex=GpuCreateImmutable(j.w,j.h,fmt,buf.data(),rowBytes);
    if(!j.gpuTex.Valid())hr=E_FAIL;
   }
  }else{
   int pw=j.box.w*4,ph=j.box.h*4;
   std::vector<unsigned char> baseBuf;UINT basePitch=0;DXGI_FORMAT baseFmt=DXGI_FORMAT_UNKNOWN;
   hr=S_OK;
   if(!j.baseReady){
    hr=decodeGpu(j.jxl,j.png,j.jpath,j.path,j.w,j.h,baseBuf,basePitch,baseFmt,j.jxlFailed);
    if(SUCCEEDED(hr)&&!j.cancelled.load(std::memory_order_acquire))j.gpuBase=GpuCreateImmutable(j.w,j.h,baseFmt,baseBuf.data(),basePitch);
   }
   if(SUCCEEDED(hr)&&!j.cancelled.load(std::memory_order_acquire)){
    std::vector<unsigned char> pbuf;UINT ppitch=0;DXGI_FORMAT pfmt=DXGI_FORMAT_UNKNOWN;bool pfail=false;
    hr=decodeGpu(j.pjxl,j.ppng,j.pjpath,j.ppath,pw,ph,pbuf,ppitch,pfmt,pfail);
    if(SUCCEEDED(hr)&&!j.cancelled.load(std::memory_order_acquire)){
     j.src="patch";
     if(!j.baseReady&&!baseBuf.empty()&&pfmt==baseFmt){
      int x0=j.box.x*4,y0=j.box.y*4,c0=std::max(0,-x0),c1=std::min(pw,j.w-x0);
      for(int r=0;r<ph;r++){int y=y0+r;if(y>=0&&y<j.h&&c1>c0)memcpy(baseBuf.data()+size_t(y)*basePitch+size_t(x0+c0)*4,pbuf.data()+size_t(r)*ppitch+size_t(c0)*4,size_t(c1-c0)*4);}
      j.gpuTex=GpuCreateImmutable(j.w,j.h,baseFmt,baseBuf.data(),basePitch);
      if(!j.gpuTex.Valid())hr=E_FAIL;
     }else{
      j.patchBuf=std::move(pbuf);j.patchPitch=ppitch;j.patchFmt=pfmt;
     }
    }
   }
  }
  j.mask1x.clear();
  j.hr=hr;j.ms=Ms(t);
  AcquireSRWLockExclusive(&decodeLock);
  bool dead=j.cancelled.load(std::memory_order_acquire);
  if(!dead)SetEvent(j.done);
  ReleaseSRWLockExclusive(&decodeLock);
  if(dead){if(j.done)CloseHandle(j.done);delete &j;}
  return;
 }
 auto one=[&](bool jx,bool png,const wchar_t*jp,const wchar_t*pp,int w,int h,unsigned char*dst,int pitch,size_t size,bool&failed)->HRESULT{HRESULT r=E_FAIL;
  if(jx){JxlArt art;if(art.Open(jp,w,h,j.format?1:3,runner?JxlThreadParallelRunner:nullptr,runner))r=art.Finish(dst,pitch);if(FAILED(r))failed=true;else j.src="jxl";}
  if(FAILED(r)&&png){PngArt art;r=art.Open(pp,UINT(w),UINT(h),j.format);if(SUCCEEDED(r))r=art.CopyTo(dst,pitch,size);if(SUCCEEDED(r))j.src="png";}
  return r;};
 hr=j.patch&&j.baseReady?S_OK:one(j.jxl,j.png,j.jpath,j.path,j.w,j.h,j.target,j.pitch,j.size,j.jxlFailed);
 if(j.patch&&SUCCEEDED(hr)){if(!j.baseReady){try{j.basePixels.assign(j.target,j.target+j.size);}catch(const std::bad_alloc&){j.basePixels.clear();}}
  int pw=j.box.w*4,ph=j.box.h*4,pitch=(pw*3+3)&~3;std::vector<unsigned char> patch;bool failed=false;try{patch.resize(size_t(pitch)*ph);}catch(const std::bad_alloc&){hr=E_OUTOFMEMORY;}
  if(SUCCEEDED(hr))hr=one(j.pjxl,j.ppng,j.pjpath,j.ppath,pw,ph,patch.data(),pitch,patch.size(),failed);
  if(SUCCEEDED(hr)){int x0=j.box.x*4,y0=j.box.y*4,c0=std::max(0,-x0),c1=std::min(pw,j.w-x0);
   for(int r=0;r<ph;r++){int y=y0+r;if(y>=0&&y<j.h&&c1>c0)memcpy(j.target+size_t(y)*j.pitch+size_t(x0+c0)*3,patch.data()+size_t(r)*pitch+size_t(c0)*3,size_t(c1-c0)*3);}j.src="patch";}}
 j.hr=hr;j.ms=Ms(t);SetEvent(j.done);}
static DWORD WINAPI DecodeWorker(void*){SetThreadPriority(GetCurrentThread(),gpuOn?THREAD_PRIORITY_NORMAL:THREAD_PRIORITY_BELOW_NORMAL);CoInitializeEx(nullptr,COINIT_MULTITHREADED);
 for(;;){AcquireSRWLockExclusive(&decodeLock);while(decodeQueue.empty())SleepConditionVariableSRW(&decodeWake,&decodeLock,INFINITE,0);DecodeJob*j=decodeQueue.front();decodeQueue.erase(decodeQueue.begin());ReleaseSRWLockExclusive(&decodeLock);DecodeRun(*j,nullptr);decodeActive.fetch_sub(1,std::memory_order_relaxed);}}
static bool SubmitDecode(DecodeJob*j){if(!(j->done=CreateEventW(nullptr,TRUE,FALSE,nullptr)))return false;
 if(!decodeWorkers)for(int i=0;i<4;i++)if(HANDLE t=CreateThread(nullptr,0,DecodeWorker,nullptr,0,nullptr)){CloseHandle(t);decodeWorkers++;}
 if(!decodeWorkers){CloseHandle(j->done);j->done=nullptr;return false;}
 decodeActive.fetch_add(1,std::memory_order_relaxed);
 AcquireSRWLockExclusive(&decodeLock);decodeQueue.push_back(j);ReleaseSRWLockExclusive(&decodeLock);WakeConditionVariable(&decodeWake);return true;}
static void Join(Shadow*s){DecodeJob*j=s->job;if(!j)return;s->job=nullptr;LONGLONG t=Now();WaitForSingleObject(j->done,INFINITE);double waited=Ms(t);CloseHandle(j->done);if(perf)pDecode+=waited;
 Bitmap*b=j->b;if(j->jxlFailed)JxlFailed(j->patch?j->baseKey:j->key,"decode");
 // 12-10: a picture the engine freed without Free (see FreeAll) is never read here; its decode is dropped.
 if(!Off(OFF_FREEALL)&&!PictureLive(b)){if(logFile){fprintf(logFile,"decode_orphan key=%08x\n",j->key);fflush(logFile);}delete j;return;}
 if(j->toGpu){
  if(SUCCEEDED(j->hr)&&j->patch&&!j->gpuTex.Valid()&&j->gpuBase.Valid()&&!j->patchBuf.empty()){
   j->gpuTex=GpuMakePatchedSprite(j->gpuBase,j->patchBuf.data(),j->patchPitch,j->patchFmt,{j->box.x*4,j->box.y*4,j->box.w*4,j->box.h*4});
   if(!j->gpuTex.Valid())j->hr=E_FAIL;
  }
  if(SUCCEEDED(j->hr)&&j->gpuTex.Valid()){
   GpuTex& target=(j->selectable&&!cg4k)?s->gAlt:s->gMain;
   GpuTex& other=(j->selectable&&!cg4k)?s->gMain:s->gAlt;
   if(!Off(OFF_RECYCLEFLUSH)&&!gpuBatch.empty())GpuFlush();   // review fix (H6): queued draws may still read target's views
   GpuRecycleTex(target);
   j->gpuTex.shared=true;target=j->gpuTex;
   GpuKeepArt(j->key,j->w,j->h,j->format,std::move(j->gpuTex),false);
   if(j->patch&&!j->baseReady&&j->gpuBase.Valid())GpuKeepArt(j->baseKey,j->w,j->h,j->format,std::move(j->gpuBase),false);
   if(j->selectable){GpuBasePixels(other,b);s->hasAlt=true;}
   s->blank=false;
  }else{Unblank(s,b);if(auto tag=assets.find(b);tag!=assets.end())tag->second.hd=false;if(j->selectable)cgApplyFailed=true;if(logFile){fprintf(logFile,"asset error %08x hr=%08lx\n",j->key,j->hr);fflush(logFile);}}
 }else{
  if(SUCCEEDED(j->hr)){auto&target=j->selectable&&!cg4k?s->alternate:s->pixels;if(j->selectable)BasePixels(s,b,cg4k?s->alternate:s->pixels);ClipMaskToBase(s,b,j->key);KeepArt(j->key,j->w,j->h,j->format,target);s->blank=false;
   if(j->patch&&!j->basePixels.empty())KeepArt(j->baseKey,j->w,j->h,j->format,j->basePixels);}
  else{Unblank(s,b);if(auto tag=assets.find(b);tag!=assets.end())tag->second.hd=false;if(j->selectable)cgApplyFailed=true;if(logFile){fprintf(logFile,"asset error %08x hr=%08lx\n",j->key,j->hr);fflush(logFile);}}
 }
 if(perf&&logFile){fprintf(logFile,"perf_load key=%08x size=%dx%d cg=%d cached=0 src=%s decode=%.1f waited=%.1f since_load=%.1f\n",j->key,b->w,b->h,j->selectable,j->src,j->ms,waited,Ms(j->submitted));}
 delete j;}
static void JoinAll(){for(auto&a:shadows)if(a.second->job)Join(a.second.get());}
struct SpritePatch {uint32_t base;Box box;};static std::unordered_map<uint32_t,SpritePatch> spritePatches;static std::unordered_map<uint32_t,uint32_t> spriteMasks;
static void SpriteIndex(){static bool read=false;if(read)return;read=true;wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\hires-sprites.txt",root);FILE*f=nullptr;if(_wfopen_s(&f,p,L"r")||!f)return;char line[160];
 while(fgets(line,sizeof line,f)){char kind=0;unsigned a=0,c=0;int x=0,y=0,w=0,h=0;
  if(line[0]=='P'&&sscanf_s(line,"%c %x %x %d %d %d %d",&kind,1,&a,&c,&x,&y,&w,&h)==7&&w>0&&h>0)spritePatches[a]={c,{x,y,w,h}};else if(line[0]=='M'&&sscanf_s(line,"%c %x %x",&kind,1,&a,&c)==3)spriteMasks[a]=c;}
 fclose(f);if(logFile){fprintf(logFile,"sprites patches=%zu masks=%zu\n",spritePatches.size(),spriteMasks.size());LogFlush();}}
// Legacy Chronicle-only assets (never shown since chronicle_proto.inc always renders the D2D Chronicle over it!)
static bool IsChronicleLegacyArt(const char*name){
 if(!name||!*name)return false;
 return strstr(name,"\x83\x4e\x83\x8d\x83\x6a\x83\x4e\x83\x8b")!=nullptr      // クロニクル*
     // Review fix (B1): 名前プレート_* is also the message window's name plate (설계도.md), not chronicle-only; the old DLL gave
     // it 4x art. RECON_OFF=plate4k skips it again.
     || (Off(OFF_PLATE4K)&&strstr(name,"\x96\xbc\x91\x4f\x83\x76\x83\x8c\x81\x5b\x83\x67\x5f")!=nullptr)  // 名前プレート_*
     || strstr(name,"\x96\xda\x89\x42\x82\xb5")!=nullptr                      // 目隠し
     || strstr(name,"\x89\x45\x8f\xe3\x81\xa3\x5f\x83\x5f\x81\x5b\x83\x4e")!=nullptr;     // 右上▲_ダーク
}
static ULONGLONG titleShownTick=0;
static bool LoadHD(Bitmap* b,const char* name,uint64_t fp){if(flowWarmStage==2||IsChronicleLegacyArt(name))return false;if(!Valid(b))return false;Init();SpriteIndex();uint32_t key=Key(name);
 auto sm=spriteMasks.find(key);uint32_t art=sm!=spriteMasks.end()?sm->second:key;auto sp=b->format?spritePatches.end():spritePatches.find(key);const SpritePatch*patch=sp!=spritePatches.end()?&sp->second:nullptr;
 if(b->format&&!RkEDMask(key)&&sm==spriteMasks.end()&&!std::binary_search(std::begin(uiGrayKeys),std::end(uiGrayKeys),key))return false;if(missing.count(key)||!wic)return false;
 uint32_t file=patch?patch->base:art;wchar_t path[MAX_PATH],jpath[MAX_PATH],ppath[MAX_PATH]{},pjpath[MAX_PATH]{};swprintf_s(path,L"%s\\hires\\%08x.png",root,file);swprintf_s(jpath,L"%s\\hires-jxl\\%08x.jxl",root,file);bool png=false,jx=JxlCurrent(file,jpath,path,png,false);
 if(RkEDAsset(file)){
  swprintf_s(path,L"%s\\ko-cards\\%08x.png",root,file);
  jx=false;png=GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES;
  if(logFile&&perf){fprintf(logFile,"subtitle_ed key=%08x present=%d base=%dx%d fmt=%d tick=%llu\n",file,int(png),b->w,b->h,b->format,GetTickCount64());LogFlush();}
 }
 if(RkDialogueCard(file)){
  swprintf_s(path,L"%s\\ko-cards\\%08x.png",root,file);
  jx=false;png=GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES;
  if(logFile&&perf){fprintf(logFile,"subtitle_card key=%08x present=%d base=%dx%d\n",file,int(png),b->w,b->h);LogFlush();}
 }
 bool ppng=false,pjx=false;if(patch){swprintf_s(ppath,L"%s\\hires-patch\\%08x.png",root,key);swprintf_s(pjpath,L"%s\\hires-patch\\%08x.jxl",root,key);pjx=JxlCurrent(key,pjpath,ppath,ppng,true);}
 if(testNoPack){png=jx=ppng=pjx=false;}
 if(!png&&!jx&&!patch&&art==key&&NtKey(key)&&!JxlIsSkipped(key)){swprintf_s(jpath,L"%s\\native-title\\%08x.jxl",root,key);jx=GetFileAttributesW(jpath)!=INVALID_FILE_ATTRIBUTES;}
 if((!png&&!jx)||(patch&&!ppng&&!pjx)){missing.insert(key);return false;}
 Timing timer(pDecode);LONGLONG lt0=Now();int w=b->w*4,h=b->h*4;PrefetchClaim(key);PrefetchDrain();bool selectable=IsCG(key)&&!Off(OFF_ALT);
 struct DecodeScope{DecodeScope(){decoding++;}~DecodeScope(){decoding--;}} decodeScope;
 auto s=Get(b,{0,0,b->w,b->h},true,false,true);if(!s)return false;struct BlankGuard{Shadow*s;Bitmap*b;~BlankGuard(){Unblank(s,b);}} guard{s,b};
 SettleFor(s);
 if(gpuOn){
  if(selectable)s->hasAlt=true;else if(s->hasAlt)DropAlternate(s);
  if(const GpuDecoded* ghit=GpuCachedArt(art,w,h,b->format)){
   GpuTex& target=(selectable&&!cg4k)?s->gAlt:s->gMain;
   GpuTex& other=(selectable&&!cg4k)?s->gMain:s->gAlt;
   if(!Off(OFF_RECYCLEFLUSH)&&!gpuBatch.empty())GpuFlush();   // review fix (H6): as in ForgetShadow
   GpuRecycleTex(target);
   target=ghit->tex;
   if(selectable)GpuBasePixels(other,b);
   s->blank=false;
   if(perf&&logFile)fprintf(logFile,"perf_load key=%08x size=%dx%d cg=%d cached=1 src=gpu_cache ms=%.2f\n",key,b->w,b->h,selectable,Ms(lt0));
  }else{
   auto*j=new DecodeJob();j->s=s;j->b=b;j->key=art;j->w=w;j->h=h;j->format=b->format;j->pitch=s->b.pitch;j->selectable=selectable;j->jxl=jx;j->png=png;j->toGpu=true;
   wcscpy_s(j->path,path);wcscpy_s(j->jpath,jpath);j->submitted=lt0;
   if(b->format&&!AuthoredGlyphMask(art)){j->mask1x.assign(b->pixels,b->pixels+size_t(b->pitch)*b->h);j->mask1xPitch=b->pitch;}
   if(patch){j->patch=true;j->baseKey=patch->base;j->box=patch->box;j->ppng=ppng;j->pjxl=pjx;wcscpy_s(j->ppath,ppath);wcscpy_s(j->pjpath,pjpath);
    if(const GpuDecoded* bh=GpuCachedArt(patch->base,w,h,b->format)){j->gpuBase=bh->tex;j->baseReady=true;}}
   if(Off(OFF_ASYNC)){if(!(j->done=CreateEventW(nullptr,TRUE,FALSE,nullptr))){delete j;return false;}DecodeRun(*j,nullptr);s->job=j;guard.s=nullptr;Join(s);}
   else{if(!SubmitDecode(j)){delete j;return false;}s->job=j;guard.s=nullptr;}
  }
 }else{
  const Decoded* hit=CachedArt(art,w,h,b->format);
  if(selectable)EnsureAlternate(s);else if(!s->alternate.empty())DropAlternate(s);auto&target=selectable&&!cg4k?s->alternate:s->pixels;
  if(hit){if(target.size()!=hit->pixels.size()){if(logFile){fprintf(logFile,"asset error %08x hr=%08lx\n",key,E_UNEXPECTED);fflush(logFile);}return false;}
   ParallelCopy(target.data(),hit->pixels.data(),target.size());if(selectable)BasePixels(s,b,cg4k?s->alternate:s->pixels);ClipMaskToBase(s,b,art);s->blank=false;
   if(perf&&logFile)fprintf(logFile,"perf_load key=%08x size=%dx%d cg=%d cached=1 src=cache ms=%.1f\n",key,b->w,b->h,selectable,Ms(lt0));}
  else{auto*j=new DecodeJob();j->s=s;j->b=b;j->key=art;j->w=w;j->h=h;j->format=b->format;j->pitch=s->b.pitch;j->selectable=selectable;j->jxl=jx;j->png=png;
   wcscpy_s(j->path,path);wcscpy_s(j->jpath,jpath);j->target=target.data();j->size=target.size();j->submitted=lt0;
   if(patch){j->patch=true;j->baseKey=patch->base;j->box=patch->box;j->ppng=ppng;j->pjxl=pjx;wcscpy_s(j->ppath,ppath);wcscpy_s(j->pjpath,pjpath);
    if(const Decoded*bh=CachedArt(patch->base,w,h,b->format);bh&&bh->pixels.size()==target.size()){ParallelCopy(target.data(),bh->pixels.data(),target.size());j->baseReady=true;}}
   if(Off(OFF_ASYNC)){if(!(j->done=CreateEventW(nullptr,TRUE,FALSE,nullptr))){delete j;return false;}DecodeRun(*j,nullptr);s->job=j;guard.s=nullptr;Join(s);}
   else{if(!SubmitDecode(j)){delete j;return false;}s->job=j;guard.s=nullptr;}}
 }
 Dirty(s,{0,0,b->w,b->h});assets[b]={name,fp,true};loads++;if(key==0xef1f6a40u||key==0xd6925685u||key==0xc1e942c6u){titleReady=true;titleShownTick=GetTickCount64();}
 if(logFile){if(patch)fprintf(logFile,"asset %08x %dx%d -> %dx%d patch_on=%08x\n",key,b->w,b->h,w,h,patch->base);else if(art!=key)fprintf(logFile,"asset %08x %dx%d -> %dx%d file=%08x\n",key,b->w,b->h,w,h,art);
  else fprintf(logFile,"asset %08x %dx%d -> %dx%d\n",key,b->w,b->h,w,h);LogFlush();}return true;}

static void ApplyCG(){if(!cgPending||flowWarmStage)return;JoinAll();SettleAll();auto t=Now();unsigned changed=0;bool want=AltWant();if(want!=cg4k){for(auto&a:shadows){auto*s=a.second.get();if(!HasAlt(s))continue;if(gpuOn){std::swap(s->gMain,s->gAlt);}else{s->pixels.swap(s->alternate);s->b.pixels=s->pixels.data();}Dirty(s,{0,0,s->b.w/4,s->b.h/4});changed++;}cg4k=want;}cgPending=false;QualityStatus();InvalidateRect(game,nullptr,FALSE);if(logFile){fprintf(logFile,"cg_apply quality=%s source_count=%u failed=%d pending=0 ms=%.3f pack=%d\n",cg4k?"4k":"base",changed,cgApplyFailed,Ms(t),int(hdPack));fflush(logFile);}}

// ------------------------------------------------------------------------------------------------ fast-jump stub pool (flowWarmStage == 2)
using LoadFn=Bitmap*(__cdecl*)(const char*);static LoadFn oldLoad,oldLoadDirect;
using FreeFn=int(__cdecl*)(Bitmap*,int);static FreeFn oldFree;
static ULONGLONG lastLoadTick=0;
static bool fcStoryEntered=false;
static int fcStartStage=2;
// review tests only (지시서3 라): the slow reference way — no fast stage 2, the whole way as stage 1 (all art and its 4x work).
// RECON_TEST_NOSTAGE2=1 starts with it; with RECON_PERF, PerfCommand 8 turns it on and 9 off, so one game can take both ways.
static bool testNoStage2=GetEnvironmentVariableW(L"RECON_TEST_NOSTAGE2",nullptr,0)>0;
struct FastStubInfo {LoadFn fn;std::string name;};
static std::unordered_set<Bitmap*> fastStubs;
static std::unordered_map<Bitmap*,FastStubInfo> fastStubMeta;
static std::vector<Bitmap*> fastStubPool;
// Review fix (stage2ui): UI pictures (text box parts, buttons, panels: the names FastStubAllowed never stubs) the engine really
// loaded in stage 2, and the bitmaps drawn from them there (the text box is built part -> layer -> layer). Blits from these keep
// their 4x work in stage 2 (Pair); sprites and backgrounds do not (decoding them made jumps many times slower). Cleared when stage 2 ends.
static std::unordered_set<Bitmap*> stage2Real,stage2Lifted;static unsigned stage2LiftBlits=0;
static const char* const uiArtWords[]={"console","sys","msg","cur","font","title","menu","save","load","cfg","conf","hist","chro","auto","btn","win","bar","plate","icon","name","waku","log","select","choice"};
static bool UiArtName(const char*n){if(!n||!*n)return false;const char*base=n;for(const char*p=n;*p;p++)if(*p=='\\'||*p=='/')base=p+1;
 std::string lo;for(const char*p=base;*p&&lo.size()<96;p++)lo.push_back(char((*p>='A'&&*p<='Z')?(*p-'A'+'a'):*p));
 for(const char*d:uiArtWords)if(lo.find(d)!=std::string::npos)return true;return false;}
static std::unordered_map<uint32_t,uint32_t> fastDims;
static void FastStubPoolRemove(Bitmap*b){
 for(size_t i=fastStubPool.size();i-->0;)if(fastStubPool[i]==b){fastStubPool.erase(fastStubPool.begin()+i);break;}
}
// Free unused pooled stubs AND hydrate any stub still held live by Majiro (bg/sprites/solid) with real 1x pixels+mask+assets!
static void FastStubFinish(){
 if((stage2LiftBlits||!stage2Lifted.empty())&&logFile){fprintf(logFile,"stage2_ui blits=%u layers=%u loads=%u\n",stage2LiftBlits,unsigned(stage2Lifted.size()),unsigned(stage2Real.size()));LogFlush();}
 stage2Real.clear();stage2Lifted.clear();stage2LiftBlits=0;
 for(Bitmap*b:fastStubPool)if(b&&oldFree)oldFree(b,1);
 fastStubPool.clear();
 auto live=std::move(fastStubMeta);
 fastStubMeta.clear();
 fastStubs.clear();
 unsigned hydrated=0,skipped=0;
 // 12-07 review (지시서3 라): log lines only — how many stubs the engine still held, and each one left a stub (why, name)
 if(!live.empty()&&logFile)fprintf(logFile,"fast_stub_live n=%u\n",unsigned(live.size()));
 auto skip=[&](const char*why,const std::string&name){skipped++;if(logFile)fprintf(logFile,"fast_stub_skip why=%s name=%s\n",why,name.c_str());};
 for(auto& kv:live){
  Bitmap*stub=kv.first;const auto&info=kv.second;
  if(!Valid(stub)||!info.fn||info.name.empty()){skip("stub",info.name);continue;}
  nesting++;Bitmap*real=info.fn(info.name.c_str());nesting--;
  if(!Valid(real)){skip("invalid",info.name);if(real&&oldFree)oldFree(real,1);continue;}
  if(real==stub){
   uint64_t fp=Fingerprint(stub);assets[stub]={info.name,fp,false};
   if(shadows.count(stub))ForgetShadow(stub);
   hydrated++;continue;
  }
  if(real->w==stub->w&&real->h==stub->h&&real->format==stub->format){
   int row=std::min(stub->pitch,real->pitch);
   for(int y=0;y<stub->h;y++)memcpy(stub->pixels+size_t(y)*stub->pitch,real->pixels+size_t(y)*real->pitch,size_t(row));
   if(stub->format&&stub->palette&&real->palette)memcpy(stub->palette,real->palette,256*sizeof(RGBQUAD));
   if(Valid(real->mask)){
    if(!Valid(stub->mask))stub->mask=((Bitmap*(__cdecl*)(int,int,int))0x43b340)(real->mask->w,real->mask->h,0);
    if(Valid(stub->mask)&&stub->mask->w==real->mask->w&&stub->mask->h==real->mask->h){
     int mrow=std::min(stub->mask->pitch,real->mask->pitch);
     for(int y=0;y<stub->mask->h;y++)memcpy(stub->mask->pixels+size_t(y)*stub->mask->pitch,real->mask->pixels+size_t(y)*real->mask->pitch,size_t(mrow));
    }
   }
   uint64_t fp=Fingerprint(stub);assets[stub]={info.name,fp,false};
   if(shadows.count(stub))ForgetShadow(stub);
   hydrated++;
  }
  else skip(real->w!=stub->w||real->h!=stub->h?"size":"format",info.name);
  if(oldFree)oldFree(real,1);
 }
 if(hydrated&&logFile){fprintf(logFile,"fast_stub_hydrate count=%u\n",hydrated);LogFlush();}
 if(skipped&&logFile){fprintf(logFile,"fast_stub_skipped n=%u\n",skipped);LogFlush();}
}
static bool FastStubAllowed(const char*n,uint32_t key,int&outFmt,bool&isSolid){
 isSolid=false;if(!n||!*n)return false;
 const char*base=n;for(const char*p=n;*p;p++)if(*p=='\\'||*p=='/')base=p+1;
 std::string lo;for(const char*p=base;*p&&lo.size()<96;p++)lo.push_back(char((*p>='A'&&*p<='Z')?(*p-'A'+'a'):*p));
 if(lo.size()>=4&&lo.compare(lo.size()-4,4,".rct")==0)outFmt=0;
 else if(lo.size()>=4&&lo.compare(lo.size()-4,4,".rc8")==0)outFmt=1;
 else if(lo.find('.')==std::string::npos)outFmt=0;
 else return false;
 // Never stub persistent UI/console/system bitmaps
 for(const char*d:uiArtWords)if(lo.find(d)!=std::string::npos)return false;
 if(lo=="black.rct"||lo=="white.rct"||lo=="red.rct"||lo=="black"||lo=="white"||lo=="red"){isSolid=true;return true;}
 if(lo.compare(0,3,"bg_")==0||lo.compare(0,2,"ev")==0||lo.compare(0,4,"netu")==0||lo.compare(0,5,"catch")==0)return true;
 if(outFmt==0&&spritePatches.count(key))return true;
 if(outFmt==1&&spriteMasks.count(key))return true;
 if(pfDims.count(key))return true;
 return false;
}
static Bitmap* LoadCommon(LoadFn fn,const char* n){if(nesting)return fn(n);nesting++;HitchTime ht(hLoadMs);
 if(flowWarmStage==2){
  if(!pfTried)PrefetchLoad();SpriteIndex();
  uint32_t key=0,canon=0;int fmt=0;bool isSolid=false,allowed=false;
  if(fcStoryEntered){
   key=Key(n);allowed=FastStubAllowed(n,key,fmt,isSolid);
   if(allowed){
    if(fmt==0){auto sp=spritePatches.find(key);canon=sp!=spritePatches.end()?sp->second.base:key;}
    else{auto sm=spriteMasks.find(key);canon=sm!=spriteMasks.end()?sm->second:key;}
    int sw=0,sh=0;
    if(isSolid){sw=800;sh=600;}
    else if(auto it=fastDims.find(canon);it!=fastDims.end()){sw=int(it->second>>16);sh=int(it->second&0xffffu);}
    else if(auto pit=pfDims.find(canon);pit!=pfDims.end()){sw=int(pit->second>>16);sh=int(pit->second&0xffffu);}
    if(sw>0&&sh>0){
     Bitmap* stub=nullptr;
     for(size_t i=fastStubPool.size();i-->0;){Bitmap*cand=fastStubPool[i];if(cand->w==sw&&cand->h==sh&&cand->format==fmt){stub=cand;fastStubPool.erase(fastStubPool.begin()+i);break;}}
     if(!stub)stub=fmt?((Bitmap*(__cdecl*)(int,int,int))0x43b340)(sw,sh,0):((Bitmap*(__cdecl*)(int,int,int))0x43b320)(sw,sh,0);
     if(stub){
      stub->keep=0;stub->mask=nullptr;
      if(stub->pixels&&stub->pitch>0&&stub->h>0)memset(stub->pixels,0,size_t(stub->pitch)*stub->h);
      fastStubs.insert(stub);fastStubMeta[stub]={fn,n?n:""};
      lastLoadTick=GetTickCount64();nesting--;return stub;
     }
    }
   }
  }
  LONGLONG engineLoad=hitch?Now():0;Bitmap*b=fn(n);lastLoadTick=GetTickCount64();if(hitch)hEngLoadMs+=Ms(engineLoad);
  if(Valid(b)){
   fastStubs.erase(b);fastStubMeta.erase(b);if(UiArtName(n))stage2Real.insert(b);
   if(allowed&&canon)fastDims[canon]=(uint32_t(b->w)<<16)|uint32_t(b->h);
   uint64_t fp=Fingerprint(b);
   auto tag=assets.find(b);bool same=tag!=assets.end()&&Key(tag->second.name.c_str())==Key(n)&&tag->second.hash==fp;
   if(!same&&shadows.count(b))ForgetShadow(b);
   assets[b]={n?n:"",fp,same&&tag->second.hd&&shadows.count(b)!=0};
  }
  nesting--;return b;
 }
 LONGLONG engineLoad=hitch?Now():0;Bitmap* b=fn(n);lastLoadTick=GetTickCount64();if(hitch)hEngLoadMs+=Ms(engineLoad);if(probe&&logFile){fprintf(logFile,"load call %s %dx%d\n",n,b?b->w:0,b?b->h:0);LogFlush();}{try{bool loaded=false;uint64_t fp=Valid(b)?Fingerprint(b):0;
  if(Valid(b)){fastStubs.erase(b);fastStubMeta.erase(b);auto tag=assets.find(b);uint32_t k=Key(n);rkplayer::asset(k);bool same=tag!=assets.end()&&Key(tag->second.name.c_str())==k&&tag->second.hash==fp;auto sh=same&&tag->second.hd?shadows.find(b):shadows.end();
   if(!Off(OFF_REUSE)&&sh!=shadows.end()&&(!IsCG(k)||Off(OFF_ALT)||HasAlt(sh->second.get()))){loaded=true;hLoadReuse++;sh->second->age=++tick;}else{if(!same)ForgetShadow(b);loaded=LoadHD(b,n,fp);}}
  if(!loaded&&hdPack&&Valid(b)&&IsCG(Key(n))&&flowWarmStage!=2&&!IsChronicleLegacyArt(n)){cgApplyFailed=true;if(logFile){fprintf(logFile,"required_asset_failed key=%08x name=%s format=%d used=%llu\n",Key(n),n,b->format,used);fflush(logFile);}}if(Valid(b))assets[b]={n,fp,loaded};if(Valid(b)&&!b->format)PrefetchAfter(Key(n));}catch(const std::bad_alloc&){cgApplyFailed=true;if(logFile)fprintf(logFile,"asset allocation fallback\n");}nesting--;}return b;}
static Bitmap* __cdecl Load(const char*n){return LoadCommon(oldLoad,n);}
static Bitmap* __cdecl LoadDirect(const char*n){return LoadCommon(oldLoadDirect,n);}
static int __cdecl Free(Bitmap* b,int force){
 if(b&&force)FastStubPoolRemove(b);
 if(b&&!force&&flowWarmStage==2&&fastStubs.count(b)){
  fastStubs.erase(b);fastStubMeta.erase(b);
  if(!b->keep&&!b->mask&&fastStubPool.size()<32){b->keep=1;fastStubPool.push_back(b);return 0;}
 }
 if(b && !force && b->keep)return oldFree(b,force);
 if(b){fastStubs.erase(b);fastStubMeta.erase(b);FastStubPoolRemove(b);stage2Real.erase(b);stage2Lifted.erase(b);}
 HitchTime ht(hFreeMs);assets.erase(b);ForgetShadow(b);return oldFree(b,force);}
// 12-10: the engine's "free every unkept picture" (0x43b020, from the script restart 0x4370d0 a 흐름 jump does) frees them
// itself, not through Free (0x43afb0). Their shadows, asset tags and pending 4K decodes stayed behind: the next quality change
// joined a decode whose picture was gone and read its size from freed memory (gpu_alloc_fail w=4 h=<a pointer>, since 12-04),
// and a new picture at a freed address met the old shadow (shadow_recreated). Do Free's bookkeeping for each picture it is
// about to free (keep!=0 ones it leaves alone, as Free does). RECON_OFF=freeall skips this.
using FreeAllFn=void(__cdecl*)();static FreeAllFn oldFreeAll;
static void __cdecl FreeAll(){
 if(!Off(OFF_FREEALL)){HitchTime ht(hFreeMs);unsigned n=0,forgot=0,jobs=0;
  for(Bitmap*b=*(Bitmap**)0x56a6ac,*next=nullptr;b;b=next){next=(Bitmap*)b->next;if(b->keep)continue;n++;
   fastStubs.erase(b);fastStubMeta.erase(b);FastStubPoolRemove(b);stage2Real.erase(b);stage2Lifted.erase(b);assets.erase(b);
   if(auto it=shadows.find(b);it!=shadows.end()){forgot++;if(it->second->job)jobs++;ForgetShadow(b);}}
  if(logFile){fprintf(logFile,"free_all pictures=%u shadows=%u pending_decodes=%u\n",n,forgot,jobs);fflush(logFile);}}
 oldFreeAll();}
using CopyFn=void(__cdecl*)(Bitmap*,Box*,Bitmap*,Box*);using AlphaFn=void(__cdecl*)(Bitmap*,Box*,Bitmap*,Box*,int);using TransformFn=void(__cdecl*)(Bitmap*,Box*,Bitmap*,Box*,double,double,double);
static CopyFn oldCopy,oldSwap;static AlphaFn oldAlpha,oldMask;static TransformFn oldTransform;
// One large 4x Copy/Mask/Alpha blit split into row bands over persistent workers. The engine's loops (0x442870, 0x440640,
// 0x443180 and their callees) touch no globals; Alpha's MMX path reads a CPU-feature flag that 0x4461b0 sets once to the
// same value, and ends with emms. A chronicle frame issues ~270 Mask blits, so dispatch must cost microseconds: workers
// spin briefly after a job, then park. The ticket packs generation|bands|next, so a band runs exactly once.
static int bandSpin=20000;   // spins before a worker parks; RECON_SPIN=n for timing runs
struct BandPool {
 std::atomic<uint64_t> ticket{0};std::atomic<int> remaining{0};void(*run)(void*,int)=nullptr;void*ctx=nullptr;uint32_t gen=0;int workers=0;bool started=false;
 static uint32_t Gen(uint64_t t){return uint32_t(t>>32);}static int Bands(uint64_t t){return int((t>>16)&0xffff);}static int Next(uint64_t t){return int(t&0xffff);}
 void Start(){started=true;wchar_t v[16]{};if(GetEnvironmentVariableW(L"RECON_SPIN",v,16))bandSpin=std::max(1,_wtoi(v));int n=int(std::thread::hardware_concurrency());workers=std::clamp(n-2,0,std::max(7,n/2-1));for(int i=0;i<workers;i++)std::thread([this]{Loop();}).detach();}   // up to one per physical core on big machines
 bool Take(uint32_t g){uint64_t t=ticket.load(std::memory_order_acquire);for(;;){if(Gen(t)!=g||Next(t)>=Bands(t))return false;
  if(ticket.compare_exchange_weak(t,t+1,std::memory_order_acq_rel,std::memory_order_acquire)){run(ctx,Next(t));remaining.fetch_sub(1,std::memory_order_acq_rel);return true;}}}
 void Loop(){uint32_t seen=0;for(;;){uint64_t t;int spins=0;while(Gen(t=ticket.load(std::memory_order_acquire))==seen){if(++spins<bandSpin)YieldProcessor();else{WaitOnAddress((volatile VOID*)&ticket,&t,sizeof(t),INFINITE);spins=0;}}seen=Gen(t);while(Take(seen)){}}}
 void Run(int n,void(*fn)(void*,int),void*c){run=fn;ctx=c;remaining.store(n,std::memory_order_relaxed);ticket.store((uint64_t(++gen)<<32)|(uint64_t(n)<<16),std::memory_order_release);WakeByAddressAll((PVOID)&ticket);
  while(Take(gen)){}while(remaining.load(std::memory_order_acquire)>0)YieldProcessor();}
};
static BandPool bandPool;static int bandParity[3]{};   // per kind: Copy, Mask, Alpha
static void BandsRun(int bands,void(*fn)(void*,int),void*ctx){if(bands>=2&&!bandPool.started)bandPool.Start();if(bands<2||!bandPool.workers){for(int k=0;k<bands;k++)fn(ctx,k);return;}bandPool.Run(bands,fn,ctx);}
struct BandBlit {CopyFn copy;AlphaFn alpha;Bitmap*a;Bitmap*b;Box x,y;int t,bands;};
static void BandRun(void*p,int k){auto&j=*(BandBlit*)p;int r0=MulDiv(j.x.h,k,j.bands),r1=MulDiv(j.x.h,k+1,j.bands);Box bx{j.x.x,j.x.y+r0,j.x.w,r1-r0},by{j.y.x,j.y.y+r0,j.y.w,r1-r0};
 if(j.copy)j.copy(j.a,&bx,j.b,&by);else j.alpha(j.a,&bx,j.b,&by,j.t);}
static void Single(const BandBlit&j){Box x=j.x,y=j.y;if(j.copy)j.copy(j.a,&x,j.b,&y);else j.alpha(j.a,&x,j.b,&y,j.t);}
static std::vector<BYTE> Rows(Bitmap*b,int y,int h){std::vector<BYTE> v;if(b&&b->pixels&&y>=0&&h>0&&y+h<=b->h)v.assign(b->pixels+size_t(y)*b->pitch,b->pixels+size_t(y+h)*b->pitch);return v;}
static void PutRows(Bitmap*b,int y,const std::vector<BYTE>&v){if(!v.empty())memcpy(b->pixels+size_t(y)*b->pitch,v.data(),v.size());}
// Big blits between different bitmaps run as bands; small or same-bitmap ones stay on this thread. The first 40 banded
// blits of each kind in a perf run also run single-threaded from the same start and must match byte for byte (pixels, mask).
static void Banded(CopyFn copy,AlphaFn alpha,Bitmap*a,Box x,Bitmap*b,Box y,int t){
 int64_t px=int64_t(x.w)*x.h;BandBlit j{copy,alpha,a,b,x,y,t,a==b||a->pixels==b->pixels||(a->mask&&b->mask&&a->mask->pixels==b->mask->pixels)?1:int(std::min<int64_t>({px/24576,int64_t(x.h)/16,8}))};   // smaller cut-offs measured slower (dispatch, contention)
 if(j.bands>=2&&!bandPool.started)bandPool.Start();if(j.bands<2||!bandPool.workers){Single(j);return;}
 int kind=copy?0:alpha==oldAlpha?2:1;if(!parity||bandParity[kind]>=40){bandPool.Run(j.bands,BandRun,&j);return;}
 auto p0=Rows(b,y.y,y.h),m0=Rows(b->mask,y.y,y.h);bandPool.Run(j.bands,BandRun,&j);auto p1=Rows(b,y.y,y.h),m1=Rows(b->mask,y.y,y.h);
 PutRows(b,y.y,p0);PutRows(b->mask,y.y,m0);Single(j);bool same=p1==Rows(b,y.y,y.h)&&m1==Rows(b->mask,y.y,y.h);bandParity[kind]++;
 if(logFile){fprintf(logFile,"perf_band_parity n=%d kind=%c bands=%d size=%dx%d mask=%d equal=%d\n",bandParity[kind],"CMA"[kind],j.bands,x.w,x.h,b->mask!=nullptr,same);fflush(logFile);}}
static bool chronicleOpen=false;   // the game's 연표 script is up (defer.inc); the 연표 view (chronicle_proto.inc) covers it
namespace cproto{void Tick();void Frame();bool Shown();bool Covered();bool MapUp();}   // chronicle_proto.inc: the 연표 view
static Box Scale(Box r){return {r.x*4,r.y*4,r.w*4,r.h*4};}
// cover: the blit is a Copy over all of b, so a new shadow for b is taken blank (no upscale it would overwrite at once).
static bool Pair(Bitmap* a,Box* ar,Bitmap* b,Box* br,Shadow*& sa,Shadow*& sb,bool swap=false,bool useMask=false,bool cover=false,bool transform=false){
 // Review fix (stage2ui): in stage 2 only blits from UI pictures really loaded there, or from bitmaps drawn from them, pair; Get/LoadHD
 // see stage 1 meanwhile, so the source gets its 4x art and the target (the text box layers) a shadow that keeps it after arrival.
 struct StageLift{int keep=-1;~StageLift(){if(keep>=0)flowWarmStage=keep;}} lift;
 if(flowWarmStage==2){if(Off(OFF_STAGE2UI)||(!stage2Real.count(a)&&!stage2Lifted.count(a)))return false;lift.keep=2;flowWarmStage=1;}
 if(!Valid(a)||!Valid(b)||ar->x<0||ar->y<0||ar->w<0||ar->h<0||ar->x+ar->w>a->w||ar->y+ar->h>a->h)return false;
 if(!transform&&(br->x<0||br->y<0||br->x+br->w>b->w||br->y+br->h>b->h))return false;
 if(transform){Box visible=Clip(b,*br);if(visible.w<=0||visible.h<=0)return false;}
 if(!shadows.count(a)&&!shadows.count(b)&&lift.keep<0)return false;bool fresh=cover&&!shadows.count(b);sa=Get(a,*ar,true,useMask);sb=Get(b,*br,true,useMask,fresh&&sa!=nullptr);
 if(sa&&sb){try{if(HasAlt(sa)||HasAlt(sb)){EnsureAlternate(sb);if(swap||HasAlt(sa))EnsureAlternate(sa);}}catch(...){Unblank(sb,b);throw;}if(lift.keep>=0){stage2Lifted.insert(b);stage2LiftBlits++;}return true;}cgApplyFailed=true;return false;}
static void TraceBlit(char kind,Bitmap*a,const Box&ar,Bitmap*b,const Box&br,int t){if(!perf||!logFile||(pPresent!=150&&!traceFrames&&!traceRecord))return;Bitmap*screen=*(Bitmap**)0x56a6a8;auto named=assets.find(a);auto sa=shadows.find(a),sb=shadows.find(b);bool altA=sa!=shadows.end()&&HasAlt(sa->second.get()),altB=sb!=shadows.end()&&HasAlt(sb->second.get());
 char note[512];sprintf_s(note,"trace %c src=%p %dx%d box=%d,%d,%d,%d dst=%s%p %dx%d at=%d,%d t=%d shadows=%d%d alt=%d%d mask=%d name=%.200s\n",kind,(void*)a,a->w,a->h,ar.x,ar.y,ar.w,ar.h,b==screen?"SCREEN ":"",(void*)b,b->w,b->h,br.x,br.y,t,sa!=shadows.end(),sb!=shadows.end(),altA,altB,a->mask!=nullptr,named!=assets.end()?named->second.name.c_str():"");TraceNote(note);}
static void __cdecl Copy(Bitmap* a,Box* ar,Bitmap* b,Box* br){Box target{br->x,br->y,ar->w,ar->h};br=&target;if(nesting){oldCopy(a,ar,b,br);return;}
 Bitmap*screen=*(Bitmap**)0x56a6a8;
 if(flowWarmStage==2&&(b==screen||fastStubs.count(a)||fastStubs.count(b)))return;
 if(b==screen){screenDrawn=true;if(!chronicleSeen&&IsChronicleArt(a))chronicleSeen=true;}
 TraceBlit('C',a,*ar,b,*br,0);nesting++;HitchTime hook(hHookMs);
 if(gpuOn&&b==screen&&cproto::Covered()){CoveredNoteBox(*br);{HitchTime engine(hEngBlitMs);oldCopy(a,ar,b,br);}nesting--;return;}
 Shadow *sa=nullptr,*sb=nullptr;bool hd=false,deferred=false;bool cover=a!=b&&a->pixels!=b->pixels&&br->x==0&&br->y==0&&ar->w==b->w&&ar->h==b->h;
 try{HitchTime pair(hPairMs);hd=Pair(a,ar,b,br,sa,sb,false,false,cover);}catch(const std::bad_alloc&){cgApplyFailed=true;}
 if(hd){BlitTiming timer('C',ar->w,ar->h);Box x=Scale(*ar),y=Scale(*br);
  if(gpuOn){
   if(GpuEnsureWritable(sb->gMain,sb->b.w,sb->b.h,b->format,!cover))GpuBlitOp('C',a,sa->gMain,nullptr,sb->gMain,nullptr,x,y,0,b->format!=0);
   if(HasAlt(sa)||HasAlt(sb)){if(GpuEnsureWritable(sb->gAlt,sb->b.w,sb->b.h,b->format,!cover))GpuBlitOp('C',a,HasAlt(sa)?sa->gAlt:sa->gMain,nullptr,sb->gAlt,nullptr,x,y,0,b->format!=0);}
  }else if(!(deferred=Defer('C',a,b,sa,sb,x,y,0))){Banded(oldCopy,nullptr,&sa->b,x,&sb->b,y,0);if(!sa->alternate.empty()||!sb->alternate.empty()){auto aa=AltBitmap(sa),bb=AltBitmap(sb);Banded(oldCopy,nullptr,&aa,x,&bb,y,0);}}
  sb->blank=false;blits++;}
 {HitchTime engine(hEngBlitMs);oldCopy(a,ar,b,br);}
 if(hd){HitchTime snap(hSnapMs);Snapshot(sb,b,*br);if(sa!=sb&&!HasAlt(sa)&&br->x==0&&br->y==0&&ar->w==b->w&&ar->h==b->h&&HasAlt(sb))DropAlternate(sb);}nesting--;}
static void __cdecl Swap(Bitmap* a,Box* ar,Bitmap* b,Box* br){Box target{br->x,br->y,ar->w,ar->h};br=&target;if(nesting){oldSwap(a,ar,b,br);return;}
 if(flowWarmStage==2&&(b==*(Bitmap**)0x56a6a8||fastStubs.count(a)||fastStubs.count(b)))return;
 nesting++;Shadow *sa=nullptr,*sb=nullptr;bool hd=false;try{hd=Pair(a,ar,b,br,sa,sb,true);}catch(const std::bad_alloc&){cgApplyFailed=true;}
 if(hd){BlitTiming timer('S',ar->w,ar->h);Box x=Scale(*ar),y=Scale(*br);
  if(gpuOn){
   if(GpuEnsureWritable(sa->gMain,sa->b.w,sa->b.h,a->format)&&GpuEnsureWritable(sb->gMain,sb->b.w,sb->b.h,b->format))GpuSwapOp(sa->gMain,x,sb->gMain,y);
   if(HasAlt(sa)||HasAlt(sb)){if(GpuEnsureWritable(sa->gAlt,sa->b.w,sa->b.h,a->format)&&GpuEnsureWritable(sb->gAlt,sb->b.w,sb->b.h,b->format))GpuSwapOp(sa->gAlt,x,sb->gAlt,y);}
  }else{SettleAll();oldSwap(&sa->b,&x,&sb->b,&y);if(!sa->alternate.empty()||!sb->alternate.empty()){auto aa=AltBitmap(sa),bb=AltBitmap(sb);oldSwap(&aa,&x,&bb,&y);}}
  blits++;}
 oldSwap(a,ar,b,br);if(hd){Snapshot(sa,a,*ar);Snapshot(sb,b,*br);}nesting--;}
static void AlphaCommon(AlphaFn fn,Bitmap* a,Box* ar,Bitmap* b,Box* br,int alpha){Box target{br->x,br->y,ar->w,ar->h};br=&target;if(nesting){fn(a,ar,b,br,alpha);return;}
 Bitmap*screen=*(Bitmap**)0x56a6a8;
 if(flowWarmStage==2&&(b==screen||fastStubs.count(a)||fastStubs.count(b)))return;
 if(b==screen){screenDrawn=true;if(!chronicleSeen&&IsChronicleArt(a))chronicleSeen=true;}
 hAlphas++;
 TraceBlit(fn==oldAlpha?'A':'M',a,*ar,b,*br,alpha);nesting++;HitchTime hook(hHookMs);
 if(gpuOn&&b==screen&&cproto::Covered()){CoveredNoteBox(*br);{HitchTime engine(hEngBlitMs);fn(a,ar,b,br,alpha);}nesting--;return;}
 Shadow *sa=nullptr,*sb=nullptr;bool hd=false,deferred=false;try{HitchTime pair(hPairMs);hd=Pair(a,ar,b,br,sa,sb,false,fn==oldMask);}catch(const std::bad_alloc&){cgApplyFailed=true;}
 if(hd){BlitTiming timer(fn==oldAlpha?'A':'M',ar->w,ar->h);Box x=Scale(*ar),y=Scale(*br);char k=fn==oldAlpha?'A':'M';
  if(gpuOn){
   if(GpuEnsureWritable(sb->gMain,sb->b.w,sb->b.h,b->format)){
    GpuTex*sm=(k=='M'&&sa->maskShadow)?&sa->maskShadow->gMain:nullptr;
    GpuTex*dm=nullptr;if(k=='M'&&sb->maskShadow&&GpuEnsureWritable(sb->maskShadow->gMain,sb->maskShadow->b.w,sb->maskShadow->b.h,1))dm=&sb->maskShadow->gMain;
    GpuBlitOp(k,a,sa->gMain,sm,sb->gMain,dm,x,y,alpha,b->format!=0);
   }
   if(HasAlt(sa)||HasAlt(sb)){
    if(GpuEnsureWritable(sb->gAlt,sb->b.w,sb->b.h,b->format)){
     GpuTex*sma=(k=='M'&&sa->maskShadow)?(HasAlt(sa->maskShadow)?&sa->maskShadow->gAlt:&sa->maskShadow->gMain):nullptr;
     GpuTex*dma=nullptr;if(k=='M'&&sb->maskShadow&&GpuEnsureWritable(sb->maskShadow->gAlt,sb->maskShadow->b.w,sb->maskShadow->b.h,1))dma=&sb->maskShadow->gAlt;
     GpuBlitOp(k,a,HasAlt(sa)?sa->gAlt:sa->gMain,sma,sb->gAlt,dma,x,y,alpha,b->format!=0);
    }
   }
  }else{
   auto blit=[&](Bitmap*p,Bitmap*q){Banded(nullptr,fn,p,x,q,y,alpha);};
   if(!(deferred=Defer(k,a,b,sa,sb,x,y,alpha))){blit(&sa->b,&sb->b);if(!sa->alternate.empty()||!sb->alternate.empty()){auto aa=AltBitmap(sa),bb=AltBitmap(sb);blit(&aa,&bb);}}
  }
  blits++;}
 {HitchTime engine(hEngBlitMs);fn(a,ar,b,br,alpha);}
 if(hd){HitchTime snap(hSnapMs);Snapshot(sb,b,*br);if(fn==oldMask&&b->mask){auto m=shadows.find(b->mask);if(m!=shadows.end())Snapshot(m->second.get(),b->mask,*br);}}nesting--;}
static void __cdecl Alpha(Bitmap*a,Box*x,Bitmap*b,Box*y,int t){AlphaCommon(oldAlpha,a,x,b,y,t);}static void __cdecl Mask(Bitmap*a,Box*x,Bitmap*b,Box*y,int t){AlphaCommon(oldMask,a,x,b,y,t);}
static void __cdecl Transform(Bitmap*a,Box*x,Bitmap*b,Box*y,double angle,double sx,double sy){if(nesting){oldTransform(a,x,b,y,angle,sx,sy);return;}
 Bitmap*screen=*(Bitmap**)0x56a6a8;
 if(flowWarmStage==2&&(b==screen||fastStubs.count(a)||fastStubs.count(b)))return;
 if(b==screen)screenDrawn=true;
 nesting++;
 if(gpuOn&&b==screen&&cproto::Covered()){CoveredNoteBox(*y);oldTransform(a,x,b,y,angle,sx,sy);nesting--;return;}
 Shadow *sa=nullptr,*sb=nullptr;bool hd=false;try{hd=Pair(a,x,b,y,sa,sb,false,true,false,true);}catch(const std::bad_alloc&){cgApplyFailed=true;}
 if(hd){if(perf&&logFile&&(y->x<0||y->y<0||y->x+y->w>b->w||y->y+y->h>b->h)){static int count=0;if(count++<32){fprintf(logFile,"transform4k clipped_target src=%dx%d dst=%dx%d box=%d,%d,%d,%d scale=%.3f,%.3f\n",a->w,a->h,b->w,b->h,y->x,y->y,y->w,y->h,sx,sy);fflush(logFile);}}
  BlitTiming timer('T',x->w,x->h);Box xx=Scale(*x),yy=Scale(*y);
  if(gpuOn){
   if(GpuEnsureWritable(sb->gMain,sb->b.w,sb->b.h,b->format)){
    GpuTex*sm=sa->maskShadow?&sa->maskShadow->gMain:nullptr;
    GpuTex*dm=nullptr;if(sb->maskShadow&&GpuEnsureWritable(sb->maskShadow->gMain,sb->maskShadow->b.w,sb->maskShadow->b.h,1))dm=&sb->maskShadow->gMain;
    GpuTransformOp(a,sa->gMain,sm,sb->gMain,dm,xx,yy,angle,sx,sy);
   }
   if(HasAlt(sa)||HasAlt(sb)){
    if(GpuEnsureWritable(sb->gAlt,sb->b.w,sb->b.h,b->format)){
     GpuTex*sma=sa->maskShadow?(HasAlt(sa->maskShadow)?&sa->maskShadow->gAlt:&sa->maskShadow->gMain):nullptr;
     GpuTex*dma=nullptr;if(sb->maskShadow&&GpuEnsureWritable(sb->maskShadow->gAlt,sb->maskShadow->b.w,sb->maskShadow->b.h,1))dma=&sb->maskShadow->gAlt;
     GpuTransformOp(a,HasAlt(sa)?sa->gAlt:sa->gMain,sma,sb->gAlt,dma,xx,yy,angle,sx,sy);
    }
   }
  }else{SettleAll();oldTransform(&sa->b,&xx,&sb->b,&yy,angle,sx,sy);if(!sa->alternate.empty()||!sb->alternate.empty()){auto aa=AltBitmap(sa),bb=AltBitmap(sb);oldTransform(&aa,&xx,&bb,&yy,angle,sx,sy);}}
  blits++;}
 oldTransform(a,x,b,y,angle,sx,sy);if(hd){Snapshot(sb,b,*y);if(b->mask){auto m=shadows.find(b->mask);if(m!=shadows.end())Snapshot(m->second.get(),b->mask,*y);}}nesting--;}
static HWND Game(){return ((HWND(__cdecl*)())0x43aa00)();}
// 5a (12-14): the title bar says 「레콩키스타」. The engine titles its window once, CreateWindowExA with majiro.env TITLEBAR (Japanese
// CP932, kept as it is); its three SetWindowTextA (0x420f45, 0x420fb0, 0x4257e7) run only when [0x47aa88]!=1, never in a retail run.
// Every title of ours goes through GameTitle, and every WM_SETTEXT the game window gets is answered in FCGameProc with titleWant by
// DefWindowProcW (Unicode, whatever the system's ANSI code page): one from elsewhere is logged once and the title stays ours.
static const wchar_t*const TITLE_KO=L"레콩키스타";static wchar_t titleWant[256]=L"레콩키스타";static bool titleOwn=false,titleForeign=false;
static void GameTitle(const wchar_t*t){wcsncpy_s(titleWant,t,_TRUNCATE);if(HWND g=Game()){titleOwn=true;SetWindowTextW(g,titleWant);titleOwn=false;}}
static LRESULT GameTitleText(HWND h){if(!titleOwn&&!titleForeign){titleForeign=true;if(logFile){fprintf(logFile,"window_title foreign set kept\n");fflush(logFile);}}return DefWindowProcW(h,WM_SETTEXT,0,(LPARAM)titleWant);}
static View Viewport(HWND hwnd){RECT r{};GetClientRect(hwnd,&r);int w=r.right,h=r.bottom;if(w*3>h*4)w=h*4/3;else h=w*3/4;return {(r.right-w)/2,(r.bottom-h)/2,w,h};}
static void ToLogical(const View&v,int&x,int&y){x=(int)floor(double(x-v.x)*800/std::max(1,v.w));y=(int)floor(double(y-v.y)*600/std::max(1,v.h));}
static void ToPhysical(const View&v,LONG&x,LONG&y){x=v.x+(int)ceil(double(x)*v.w/800);y=v.y+(int)ceil(double(y)*v.h/600);}
static BOOL WINAPI Invalidate(HWND h,const RECT* r,BOOL erase){if(r&&h==Game()){auto v=Viewport(h);RECT z{v.x+MulDiv(r->left,v.w,800),v.y+MulDiv(r->top,v.h,600),v.x+(int)ceil(double(r->right)*v.w/800),v.y+(int)ceil(double(r->bottom)*v.h/600)};return InvalidateRect(h,&z,erase);}return InvalidateRect(h,r,erase);}
// 1.4 시험(RECON_PERF, op 236): 숨은 데스크톱엔 진짜 커서가 없어(GetCursorPos 는 입력 데스크톱에서만) 엔진의 영역 판정이 엉뚱하다 —
// 시험이 정한 논리 좌표를 돌려준다. 시험 op 를 보내지 않으면 언제나 꺼져 있다.
static bool testCursor=false;static int testCursorX=0,testCursorY=0;
static BOOL WINAPI ToClient(HWND h,LPPOINT p){if(testCursor&&h==Game()){p->x=testCursorX;p->y=testCursorY;return TRUE;}BOOL ok=ScreenToClient(h,p);if(ok&&h==Game()){auto v=Viewport(h);int x=p->x,y=p->y;ToLogical(v,x,y);p->x=x;p->y=y;}return ok;}
static BOOL WINAPI ToScreen(HWND h,LPPOINT p){if(h==Game()){auto v=Viewport(h);ToPhysical(v,p->x,p->y);}return ClientToScreen(h,p);}
// The chronicle drags with the cursor clipped to ClientToScreen(0,0) plus the engine's 800x600 size, which in HD was an
// 800x600 box of physical pixels at the viewport's corner. Map the logical box onto the viewport. Probe runs never clip.
static BOOL WINAPI ClipToGame(const RECT* r){HWND g=Game();if(!r||!g)return ClipCursor(r);POINT o{0,0};ToScreen(g,&o);POINT a{r->left-o.x,r->top-o.y},b{r->right-o.x+1,r->bottom-o.y+1};ToScreen(g,&a);ToScreen(g,&b);RECT s{a.x,a.y,b.x,b.y};
 if(logFile){fprintf(logFile,"clip_cursor logical=%ld,%ld,%ld,%ld screen=%ld,%ld,%ld,%ld\n",r->left-o.x,r->top-o.y,r->right-o.x+1,r->bottom-o.y+1,s.left,s.top,s.right,s.bottom);fflush(logFile);}
 return probe?TRUE:ClipCursor(&s);}
// Legacy input callback 41b560 reads WM_MOUSEMOVE LPARAM directly at 41ba00.
// It rejects physical coordinates >=800x600 before hit testing; convert at this consumer.
static bool FCBlockInput(UINT);
static bool ConsoleKey(UINT msg,WPARAM wp,LPARAM lp);   // below, after the VM variables
static bool BacklogKey(UINT msg,WPARAM wp,LPARAM lp);static void BacklogJump();static void BacklogLeft();   // backlog.inc
using InputFn=int(__cdecl*)(HWND,UINT,WPARAM,LPARAM);static InputFn oldInput;
static int __cdecl Input(HWND h,UINT msg,WPARAM wp,LPARAM lp){
 if(h==Game()&&FCBlockInput(msg))return 1;
 if(h==Game()&&(BacklogKey(msg,wp,lp)||ConsoleKey(msg,wp,lp)))return 1;
 if(h==Game()&&((msg>=WM_MOUSEMOVE&&msg<=WM_MBUTTONDBLCLK)||(msg>=WM_XBUTTONDOWN&&msg<=WM_XBUTTONDBLCLK))){
  auto v=Viewport(h);int x=(short)LOWORD(lp),y=(short)HIWORD(lp);
  ToLogical(v,x,y);
  lp=MAKELPARAM((WORD)(short)x,(WORD)(short)y);
 }
 return oldInput(h,msg,wp,lp);
}

// Review unlock uses virtual integer records, never writes completion flags to the save table.
static const uint32_t reviewIds[]={0xa23038c5,0xaf541358,0x948dd22a,0xe644c876,0xc177171a,0x38f5e23c};
struct Variable {uint32_t hash,type,scope;int value;};static_assert(sizeof(Variable)==16,"VM variable ABI");
static Variable flowFast{0xb32354beu,0,0,0},flowMark{0x22e2e43eu,0,0,0};static Variable reviewVars[6]{};static Variable configVisibleVar{0xfe9ea26bu,0,0,0};
static Variable* ReviewVar(uint32_t hash){if(!reviewEnabled)return nullptr;for(unsigned i=0;i<6;i++)if(reviewIds[i]==hash){reviewVars[i]={hash,0,0,1};return &reviewVars[i];}return nullptr;}
// 연표: chronicle.mjo's display reads of its cell table (bit 0 hidden, bit 1 link locked) are ANDed with this (build_storymap
// review_chronicle), so with the review unlock on every cell reads as open. The saved table itself is never touched.
static Variable reviewChronicle{0x8763b40au,0,0,-1};
static Variable* ReviewChronicle(uint32_t hash){if(hash!=reviewChronicle.hash)return nullptr;reviewChronicle.value=reviewEnabled?~3:-1;return &reviewChronicle;}
static Variable* FCVar(uint32_t,const Variable*);
static void SeedFlowRead();   // seedjump.inc: 씨앗을 불러온 뒤 본문이 저장된 자리에서 다시 돌 때 기록 버퍼를 되돌린다(13.2)
static bool FCReplaying();   // flow.inc: a story flow replay is on
static bool FCLoadingActive();
using VarFn=Variable*(__cdecl*)(Variable*,short*);using VarHashFn=Variable*(__cdecl*)(uint32_t);static VarFn oldVarFind,oldVarWrite;static VarHashFn oldVarHash;
static void ChoiceAtWait(Variable*v);         // a choice waiting for the pause loop (below)
#include "captions.inc"
#include "player.inc"
static Variable* __cdecl VarFind(Variable*v,short*index){if(v&&v->scope==0){if(rkvoice::known(v->hash)){SeedFlowRead();rkvoice::dispatch(v->hash);return &flowFast;}if(auto p=FCVar(v->hash,nullptr))return p;if(v->hash==flowFast.hash){SeedFlowRead();return &flowFast;}if(v->hash==flowMark.hash)return &flowMark;if(v->hash==configVisibleVar.hash)return &configVisibleVar;if(auto p=ReviewVar(v->hash))return p;if(auto p=ReviewChronicle(v->hash))return p;}Variable*p=oldVarFind(v,index);ChoiceAtWait(p);return p;}
static bool MapTabPressed(const Variable*v);   // the text box's 「지도」 button (below)
static bool BlRetPressed(const Variable*v);static bool BlChoiceWheel(Variable*v);static bool BlKeyOpen();   // d2dbacklog.inc: 기록의 들머리(@ret 6, 선택지 휠, PgUp)
static void ReplayNoSave(Variable*v);         // a save or load chosen in a replay (below)
static Variable* __cdecl VarWrite(Variable*v,short*index){if(v&&v->hash==0x1d87e48eu)rkplayer::pauseFlag(v->value);if(MapTabPressed(v)||BlRetPressed(v)||BlChoiceWheel(v))return oldVarWrite(v,index);ReplayNoSave(v);if(v&&v->scope==0){if(auto p=FCVar(v->hash,v))return p;if(v->hash==flowFast.hash){int st=v->value;if(FCLoadingActive()&&st==2&&fcStartStage<2)st=fcStartStage;int prev=flowWarmStage;flowFast.value=st;flowWarmStage=st;if(prev==2&&st!=2){fcStoryEntered=false;FastStubFinish();}return &flowFast;}if(v->hash==flowMark.hash){flowMark.value=v->value;flowArriveTick=GetTickCount64();if(v->value>0){GameTitle(L"레콩키스타 · 검수용 재생 (F11: 이야기 흐름)");if(forceStartupFullscreen){forceStartupFullscreen=false;PostMessageW(Game(),WM_KEYDOWN,VK_F4,0);}}if(logFile){fprintf(logFile,"flow_arrived=%d fast=%d\n",v->value,flowFast.value);fflush(logFile);}return &flowMark;}if(v->hash==configVisibleVar.hash){configVisibleVar.value=v->value;PostMessageW(Game(),WM_APP+81,0,0);return &configVisibleVar;}if(auto p=ReviewVar(v->hash))return p;}return oldVarWrite(v,index);}
static Variable* __cdecl VarHash(uint32_t hash){if(rkvoice::known(hash)){rkvoice::dispatch(hash);return &flowFast;}if(auto p=FCVar(hash,nullptr))return p;if(hash==flowFast.hash)return &flowFast;if(hash==flowMark.hash)return &flowMark;if(hash==configVisibleVar.hash)return &configVisibleVar;if(auto p=ReviewVar(hash))return p;if(auto p=ReviewChronicle(hash))return p;return oldVarHash(hash);}
static Variable* VarOf(uint32_t hash){return oldVarHash?oldVarHash(hash):nullptr;}   // a VM variable by its hash, the engine's own lookup
// The text box's buttons by key (11-25, the user: 「플레이 창에서 단축키로 게임 조작 가능하게. 지금은 하단 커맨드들은
// 마우스로만 작동해」): a key is a choice the way console.mjo's own non-button handlers ($lclick/$rclick/$mroll@CONSOLE)
// make one: @ret the button's id, @is_select 2. The pause loop then runs that button's case; with 2 (not a button's 1) it
// skips the press and release art, which reads the hovered button's @no/@lx/@ly (a 1 without a hover crashed the engine,
// 11-25). Only while the pause loop waits (@is_select 0, set_pausebutton_menu). S is console.mjo's case 12 (tools/
// build_console.py: the next empty slot, as the save menu numbers them). M opens the story map.
// The text box's 「지도」 button (tools/build_console.py: console.mjo's button 11, left of 퀵 저장): its $click@CONSOLE writes
// @ret 11 after @is_select 1. That choice is taken back (@is_select 0, the pause loop goes on waiting) and the story map
// opens through the map's own menu command, once the script has returned to its wait.
static bool MapTabPressed(const Variable*v){if(!v||v->hash!=0xcaceeb7fu||v->value!=11)return false;if(Variable*sel=VarOf(0x405ba90fu))sel->value=0;
 PostMessageW(Game(),WM_COMMAND,0x7e43,0);if(logFile){fprintf(logFile,"console_map_tab\n");fflush(logFile);}return true;}
static void OpenFlowChart();
// No saving or loading during a story flow replay (11-25, the user: 「다시보기에선 세이브 로드 기능을 비활성화 시키는게
// 좋겠어」): the text box's save and load choices (불러오기 1, 퀵 저장 8, 퀵 로드 9, 저장 12; by button, $click@CONSOLE's
// @ret, or by key, ConsoleChoose) become case 13, where the game's own message box says they cannot be used now
// (tools/build_console.py save_case).
static bool SaveLoadChoice(int id){return id==1||id==8||id==9||id==12;}
static void ReplayNoSave(Variable*v){if(!v||v->hash!=0xcaceeb7fu||!SaveLoadChoice(v->value)||!FCReplaying())return;if(logFile){fprintf(logFile,"console_replay_no_save id=%d%c",v->value,10);fflush(logFile);}v->value=13;}
#include "auto_rate.inc"
static const struct ConsoleKeyButton{WPARAM vk;int id;}consoleKeys[]={{'S',12},{'Q',8},{'W',9},{'L',1},{'A',2},{VK_PRIOR,6},{VK_ESCAPE,7}};   // 빈 칸 저장, 퀵 저장, 퀵 로드, 불러오기, 자동, 기록, 설정 (written on the buttons, tools/build_console.py LABELS)
// A choice made for the pause loop: now if it waits (@is_select 0), else, if later is asked (the story map's 「연표」: the
// map closes while the script is still on its way back to the loop), at its next wait: when the loop reads @is_select 0
// (VarFind; only the pause loop reads it, console.mjo 1fd318c6), that 0 becomes the choice, within 3 s. (Not at the write of
// that 0: on 11-25 a choice put there was gone
// again before the loop read it.)
static int choiceLater=0;static ULONGLONG choiceAt=0;
static bool ConsoleChoose(int id,bool later){Variable*sel=VarOf(0x405ba90fu),*ret=VarOf(0xcaceeb7fu);if(!sel||!ret)return false;if(SaveLoadChoice(id)&&FCReplaying())id=13;
 if(sel->value==0){ret->value=id;sel->value=2;return true;}if(!later)return false;choiceLater=id;choiceAt=GetTickCount64();return true;}
static ULONGLONG blSelTick=0,blChoiceTick=0;   // d2dbacklog.inc: 콘솔·선택지 대기 고리가 @is_select 0 을, 선택지 고리가 $1ceab3b0 을 마지막으로 읽은 때
static void ChoiceAtWait(Variable*v){if(v&&v->hash==0x1ceab3b0u)blChoiceTick=GetTickCount64();if(!v||v->hash!=0x405ba90fu||v->value!=0)return;blSelTick=GetTickCount64();BacklogLeft();if(!choiceLater)return;int id=choiceLater;choiceLater=0;if(GetTickCount64()-choiceAt>3000)return;
 if(Variable*ret=VarOf(0xcaceeb7fu)){ret->value=id;v->value=2;if(logFile){fprintf(logFile,"console_choice id=%d at_wait%c",id,10);fflush(logFile);}}}
static bool ConsoleKey(UINT msg,WPARAM wp,LPARAM lp){if(msg!=WM_KEYDOWN||(lp&(1L<<30)))return false;
 if(wp=='M'){OpenFlowChart();return true;}
 if(wp=='A'&&AutoOn()){AutoRateStep();return true;}   // auto runs: its rate (auto_rate.inc)
 for(auto&k:consoleKeys){if(k.vk!=wp)continue;if(k.id==6&&BlKeyOpen()){if(logFile){fprintf(logFile,"console_key vk=%02x id=%d d2d%c",unsigned(wp),k.id,10);fflush(logFile);}return true;}if(!ConsoleChoose(k.id,false))return false;if(logFile){fprintf(logFile,"console_key vk=%02x id=%d%c",unsigned(wp),k.id,10);fflush(logFile);}return true;}
 return false;}
// The chronicle's scroll position (x $4d7f11ee max $704d8d29, y $b1fffe23 max $d95c0a13) set at once, any glide stopped.
static bool ChroniclePosition(int*x,int*y,int*xmax,int*ymax){if(!oldVarHash)return false;Variable *vx=oldVarHash(0x4d7f11eeu),*vy=oldVarHash(0xb1fffe23u),*mx=oldVarHash(0x704d8d29u),*my=oldVarHash(0xd95c0a13u);
 if(!vx||!vy||!mx||!my)return false;if(x)*x=vx->value;if(y)*y=vy->value;if(xmax)*xmax=mx->value;if(ymax)*ymax=my->value;return true;}
static bool ChronicleMoveTo(int x,int y){if(!oldVarHash)return false;Variable *vx=oldVarHash(0x4d7f11eeu),*vy=oldVarHash(0xb1fffe23u),*mx=oldVarHash(0x704d8d29u),*my=oldVarHash(0xd95c0a13u),*tx=oldVarHash(0x1d19c016u),*ty=oldVarHash(0xdc971fd6u);
 if(!vx||!vy||!mx||!my||!tx||!ty)return false;vx->value=std::clamp(x,0,std::max(0,mx->value));vy->value=std::clamp(y,0,std::max(0,my->value));tx->value=ty->value=-99;return true;}
using VoidFn=void(__cdecl*)();static VoidFn oldSeenGet,oldSeenSet;
static void __cdecl SeenGet(){if(reviewEnabled){((void(__cdecl*)(int))0x41c760)(1);return;}oldSeenGet();}
static void __cdecl SeenSet(){if(reviewEnabled){((void(__cdecl*)(int))0x41c760)(0);return;}oldSeenSet();}

#include "compare.inc"
// The story map's short name on the 연표 / map switch (11-25, the user: 「지도는 적당한 단어가 아니다」)
static const wchar_t FLOW_WORD[]=L"흐름";
// 1.4 d2dbacklog.inc(backlog.inc 뒤): 새 기록 화면이 지도의 창·D2D 를 같이 쓴다. flow.inc 가 부르는 것들
static bool blOpen=false;static ULONGLONG blCloseTick=0;
static void BlMark(int n);static void BlArrive(int gid);static void BlLoopResult(int result);static LRESULT BlProc(HWND,UINT,WPARAM,LPARAM);static void BlDraw();static void BlFrame(double ms);static void BlSearchStep(int dir);static void BlOpen(int via);static void BlTest(int op,LPARAM lp);static void DwTest(int op,LPARAM lp);static void MfTest(int op,LPARAM lp);static void MovieTraceParent(UINT m,WPARAM w,LPARAM l);
#include "flow.inc"
#include "movie.inc"
#include "mfmovie.inc"
static bool FCBlockInput(UINT m){return (fcOpen||blOpen)&&FCInputMessage(m);}

static void AddReviewMenu(){if(!oldMenu)return;HMENU m=GetSubMenu(oldMenu,0);if(!m)return;reviewMenu=m;if(GetMenuState(m,0x7e43,MF_BYCOMMAND)==UINT(-1))AppendMenuW(m,MF_STRING|MF_ENABLED,0x7e43,L"이야기 흐름\tF11");if(GetMenuState(m,REVIEW_ID,MF_BYCOMMAND)==UINT(-1)){AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING|MF_ENABLED,REVIEW_ID,L"검수용 모든 콘텐츠 개방\tCtrl+F10");}CheckMenuItem(m,REVIEW_ID,MF_BYCOMMAND|(reviewEnabled?MF_CHECKED:MF_UNCHECKED));}
static bool SetReview(bool enabled){Init();wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\review-unlock.enabled",root);
 if(enabled){HANDLE h=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);if(h==INVALID_HANDLE_VALUE)return false;DWORD written=0;BOOL ok=WriteFile(h,"1\r\n",3,&written,nullptr);CloseHandle(h);if(!ok||written!=3){DeleteFileW(path);return false;}}
 else if(!DeleteFileW(path)&&GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
 reviewEnabled=enabled;if(reviewButton)InvalidateRect(reviewButton,nullptr,FALSE);if(reviewMenu)CheckMenuItem(reviewMenu,REVIEW_ID,MF_BYCOMMAND|(enabled?MF_CHECKED:MF_UNCHECKED));if(logFile){fprintf(logFile,"review_unlock=%d original_completion_and_cg_tables_preserved\n",enabled);fflush(logFile);}return true;}
static void ToggleReview(){if(!SetReview(!reviewEnabled)){MessageBoxW(Game(),L"검수 옵션을 저장하지 못했습니다.",TITLE_KO,MB_OK|MB_ICONERROR);return;}if(reviewProbe||configProbe)return;MessageBoxW(Game(),reviewEnabled?L"모든 콘텐츠 검수 개방을 켰습니다.\n\n타이틀로 돌아가거나 추가 메뉴에 다시 들어가면 반영됩니다.\n기존 달성·CG 해금 기록은 변경하지 않습니다.":L"검수 개방을 취소했습니다.\n\n타이틀과 추가 메뉴에 다시 들어가면 원래 해금 상태로 표시됩니다.",L"검수 옵션",MB_OK|MB_ICONINFORMATION);}


// A native owner-drawn child button consumes its own press/release/capture events.
// Config's private VM flag is emitted only while its event loop is active. Not while the story map is over it (11-25: opened
// from the config screen, the map had 「CG·메뉴」 and 「모든 콘텐츠 개방」 left on top of it).
static bool ReviewButtonWanted(){return configVisibleVar.value!=0&&!fcOpen;}
static WNDPROC oldReviewButtonProc=nullptr;
static LRESULT CALLBACK ReviewButtonProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
 if((msg==WM_KEYDOWN||msg==WM_KEYUP||msg==WM_SYSKEYDOWN||msg==WM_SYSKEYUP)&&wp!=VK_SPACE)return SendMessageW(GetParent(h),msg,wp,lp);
 LRESULT result=CallWindowProcW(oldReviewButtonProc,h,msg,wp,lp);
 if((msg==WM_LBUTTONUP||msg==WM_CAPTURECHANGED||msg==WM_CANCELMODE)&&GetFocus()==h)SetFocus(GetParent(h));
 return result;
}
static void SyncReviewButton(){
 bool wanted=ReviewButtonWanted();
 if(!wanted){if(reviewButton&&(GetWindowLongW(reviewButton,GWL_STYLE)&WS_VISIBLE)){HWND parent=Game();if(parent&&GetFocus()==reviewButton)SetFocus(parent);ShowWindow(reviewButton,SW_HIDE);}return;}
 HWND parent=Game();if(!parent)return;
 if(!reviewButton){
  if(!(GetWindowLongW(parent,GWL_STYLE)&WS_CLIPCHILDREN))SetWindowLongW(parent,GWL_STYLE,GetWindowLongW(parent,GWL_STYLE)|WS_CLIPCHILDREN);
  reviewButton=CreateWindowExW(0,L"BUTTON",L"검수용 모든 콘텐츠 개방",WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,parent,(HMENU)(UINT_PTR)REVIEW_BUTTON_ID,GetModuleHandleW(nullptr),nullptr);
  if(reviewButton)oldReviewButtonProc=(WNDPROC)SetWindowLongPtrW(reviewButton,GWLP_WNDPROC,(LONG_PTR)ReviewButtonProc);
 }
 if(!reviewButton)return;
 if(!(GetWindowLongW(parent,GWL_STYLE)&WS_CLIPCHILDREN))SetWindowLongW(parent,GWL_STYLE,GetWindowLongW(parent,GWL_STYLE)|WS_CLIPCHILDREN);
 auto v=Viewport(parent);int x=v.x+MulDiv(380,v.w,800),y=v.y+MulDiv(55,v.h,600),w=MulDiv(210,v.w,800),h=MulDiv(25,v.h,600);
 RECT r{};GetWindowRect(reviewButton,&r);MapWindowPoints(nullptr,parent,(POINT*)&r,2);
 if(r.left!=x||r.top!=y||r.right-r.left!=w||r.bottom-r.top!=h){
  SetWindowPos(reviewButton,HWND_TOP,x,y,w,h,SWP_NOACTIVATE);
  int cut=std::max(3,h/5);POINT pts[6]={{cut,0},{w-cut,0},{w,h/2},{w-cut,h},{cut,h},{0,h/2}};
  HRGN region=CreatePolygonRgn(pts,6,WINDING);if(region&&!SetWindowRgn(reviewButton,region,TRUE))DeleteObject(region);
 }
 int fp=std::max(12,MulDiv(12,v.h,600));
 if(fp!=reviewFontPixels){HFONT f=CreateFontW(-fp,0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,HANGUL_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"맑은 고딕");if(f){SendMessageW(reviewButton,WM_SETFONT,(WPARAM)f,FALSE);if(reviewFont)DeleteObject(reviewFont);reviewFont=f;reviewFontPixels=fp;}}
 if(!(GetWindowLongW(reviewButton,GWL_STYLE)&WS_VISIBLE))ShowWindow(reviewButton,SW_SHOWNOACTIVATE);
}
static void DrawReviewButton(const DRAWITEMSTRUCT* di){
 int saved=SaveDC(di->hDC);RECT r=di->rcItem;
 bool down=(di->itemState&ODS_SELECTED)!=0;
 COLORREF fill=reviewEnabled?RGB(103,37,54):RGB(48,24,36);if(down)fill=RGB(126,57,70);
 HBRUSH brush=CreateSolidBrush(fill);HPEN pen=CreatePen(PS_SOLID,std::max<int>(1,(r.bottom-r.top)/25),RGB(185,128,135));
 FillRect(di->hDC,&r,brush);HGDIOBJ ob=SelectObject(di->hDC,brush),op=SelectObject(di->hDC,pen);
 int cut=std::max<int>(3,(r.bottom-r.top)/5);POINT pts[6]={{cut,1},{r.right-cut-1,1},{r.right-1,r.bottom/2},{r.right-cut-1,r.bottom-1},{cut,r.bottom-1},{1,r.bottom/2}};Polygon(di->hDC,pts,6);
 SelectObject(di->hDC,op);SelectObject(di->hDC,ob);DeleteObject(pen);DeleteObject(brush);
 if(reviewFont)SelectObject(di->hDC,reviewFont);SetBkMode(di->hDC,TRANSPARENT);SetTextColor(di->hDC,RGB(249,228,214));
 const wchar_t* label=reviewEnabled?L"개방 취소  ·  현재 켜짐":L"모든 콘텐츠 개방  ·  현재 꺼짐";
 DrawTextW(di->hDC,label,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
 if(di->itemState&ODS_FOCUS){InflateRect(&r,-cut,-4);DrawFocusRect(di->hDC,&r);}
 RestoreDC(di->hDC,saved);
}
#include "quality.inc"
#include "config_buttons.inc"
static void CALLBACK ReviewButtonTimer(HWND,UINT,UINT_PTR,DWORD){SyncReviewButton();SyncQualityButton();SyncConfigButtons();cproto::Tick();FCWarmStart();}

static void CALLBACK ProbeTimer(HWND,UINT,UINT_PTR,DWORD);
static RECT lastModeRect{},lastMonitorRect{};static HMONITOR lastModeMonitor=nullptr;
static void ApplyDisplayMode(int full,bool honorStartup){Init();SettleAll();auto tmode=Now();pMode++;if(honorStartup&&forceStartupFullscreen&&titleReady){full=1;forceStartupFullscreen=false;}game=Game();if(!game)return;FCSubclass(game);RECT currentModeRect{};GetWindowRect(game,&currentModeRect);auto modeMonitor=probe&&probeMonitor?probeMonitor:MonitorFromWindow(game,MONITOR_DEFAULTTONEAREST);MONITORINFO mi{sizeof(mi)};if(!GetMonitorInfoW(modeMonitor,&mi))return;if(displayConfigured&&fullscreen==(full!=0)&&EqualRect(&currentModeRect,&lastModeRect)&&modeMonitor==lastModeMonitor&&(!full||EqualRect(&mi.rcMonitor,&lastMonitorRect))){if(perf&&logFile){fprintf(logFile,"perf_mode request=%d serial=%u winapi_ms=%.3f skipped=1\n",full,pMode,Ms(tmode));fflush(logFile);}return;}if(probe&&!probeMonitor)probeMonitor=modeMonitor;if(!oldStyle){oldStyle=GetWindowLongA(game,GWL_STYLE);oldMenu=GetMenu(game);GetWindowRect(game,&oldRect);}AddReviewMenu();SetTimer(game,0x4845,50,ReviewButtonTimer);fullscreen=full!=0;displayConfigured=true;if(probe&&!probeNative){desired={-20000,-20000,-20000+3840,-20000+2160};SetMenu(game,nullptr);SetWindowLongA(game,GWL_STYLE,WS_POPUP);SetWindowPos(game,HWND_NOTOPMOST,desired.left,desired.top,3840,2160,SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOREDRAW);if(logFile){RECT r{};GetClientRect(game,&r);fprintf(logFile,"probe hidden mode actual=%ldx%ld\n",r.right,r.bottom);fflush(logFile);}SetTimer(game,0x4844,2500,ProbeTimer);return;}
 // Keep engine's legacy display-mode machinery in window mode. Only this wrapper controls the physical window.
 *(int*)0x56ac78=0;
 if(fullscreen){desired=mi.rcMonitor;SetMenu(game,nullptr);SetWindowLongA(game,GWL_STYLE,WS_POPUP|WS_CLIPCHILDREN|(probe?0:WS_VISIBLE));SetWindowPos(game,HWND_TOP,probe?-20000:mi.rcMonitor.left,probe?-20000:mi.rcMonitor.top,mi.rcMonitor.right-mi.rcMonitor.left,mi.rcMonitor.bottom-mi.rcMonitor.top,SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOREDRAW);}
 else{SetWindowLongA(game,GWL_STYLE,(probe?(oldStyle&~WS_VISIBLE):oldStyle)|WS_CLIPCHILDREN);SetMenu(game,oldMenu);RECT rc{0,0,1600,1200};int maxh=mi.rcWork.bottom-mi.rcWork.top-80;if(rc.bottom>maxh){rc.bottom=maxh;rc.right=maxh*4/3;}AdjustWindowRect(&rc,oldStyle,oldMenu!=nullptr);desired={mi.rcWork.left+40,mi.rcWork.top+30,mi.rcWork.left+40+rc.right-rc.left,mi.rcWork.top+30+rc.bottom-rc.top};SetWindowPos(game,HWND_NOTOPMOST,probe?-20000:desired.left,probe?-20000:desired.top,rc.right-rc.left,rc.bottom-rc.top,SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOREDRAW);}
 if(perf&&logFile){fprintf(logFile,"perf_mode request=%d serial=%u winapi_ms=%.3f\n",full,pMode,Ms(tmode));fflush(logFile);}GetWindowRect(game,&lastModeRect);lastModeMonitor=modeMonitor;lastMonitorRect=mi.rcMonitor;if(gpuOn)GpuSyncCanvas(game);if(fcOpen&&fcWindow){RECT cr{};GetClientRect(game,&cr);MoveWindow(fcWindow,0,0,cr.right,cr.bottom,TRUE);}SyncReviewButton();SyncQualityButton();SyncConfigButtons();FitMovie();InvalidateRect(game,nullptr,FALSE);if(probe)SetTimer(game,0x4844,2500,ProbeTimer);if(logFile){auto v=Viewport(game);RECT cr{};GetClientRect(game,&cr);fprintf(logFile,"mode full=%d viewport=%d,%d,%d,%d physical=%ldx%ld monitor=%ld,%ld,%ld,%ld cg4k=%d native=%d\n",full,v.x,v.y,v.w,v.h,cr.right,cr.bottom,mi.rcMonitor.left,mi.rcMonitor.top,mi.rcMonitor.right,mi.rcMonitor.bottom,cg4k,int(NativeShown()));fflush(logFile);}}
// Engine/user mode requests own the one-shot startup override; display refits must not consume it.
static void __cdecl Mode(int full){ApplyDisplayMode(full,true);}
// Refit after a display-mode change. Defer until the current Windows message has
// finished; never change the desktop mode or pull a minimized game to the front.
static const UINT WM_DISPLAYFIT=WM_APP+86;static bool displayFitQueued=false;
static void QueueDisplayFit(HWND h){if(!displayFitQueued)displayFitQueued=PostMessageW(h,WM_DISPLAYFIT,0,0)!=FALSE;}
// Native callback 43f9f0 overwrites WINDOWPOS.cx/cy at 43fddd for every window-mode size request.
// Suppress only that handler's legacy sizing branch, leaving other callbacks and normal window moves intact.
static int __cdecl GetMode(){return fullscreen?1:0;}
using LayoutFn=int(__cdecl*)(HWND,UINT,WPARAM,LPARAM);static LayoutFn oldLayout;
static int __cdecl Layout(HWND h,UINT msg,WPARAM wp,LPARAM lp){
 if(displayConfigured&&h==Game()){
  if(msg==WM_DISPLAYFIT){displayFitQueued=false;if(fullscreen&&!IsIconic(h))ApplyDisplayMode(1,false);return 1;}
  if(fullscreen&&(msg==WM_DISPLAYCHANGE||msg==WM_DPICHANGED||(msg==WM_ACTIVATEAPP&&wp))){
   QueueDisplayFit(h);if(msg==WM_DISPLAYCHANGE||msg==WM_DPICHANGED)return 1;
  }
  if(msg==WM_APP+81){SyncReviewButton();SyncQualityButton();SyncConfigButtons();return 1;}
  if(msg==WM_APP+82){BacklogJump();return 1;}   // backlog.inc: from the 기록
  if(msg==WM_APP+88){BlOpen(int(wp));return 1;}   // 1.4 d2dbacklog.inc: 새 기록 화면(들머리에서 보낸 것)
  if(perf&&msg==WM_APP+80&&wp>=220&&wp<240){BlTest(int(wp),lp);return 1;}   // 1.4 d2dbacklog.inc 시험
  if(perf&&msg==WM_APP+80&&wp>=240&&wp<250){DwTest(int(wp),lp);return 1;}   // 1.4 dwritetext.inc 시험
  if(perf&&msg==WM_APP+80&&wp>=250&&wp<260){MfTest(int(wp),lp);return 1;}   // 1.4 mfmovie.inc 시험
  if(perf&&msg==WM_APP+80){PerfCommand(h,wp);return 1;}
  if(perf&&msg==WM_APP+87){SeedTestJump(int(wp));return 1;}   // tests (seedjump.inc): a main jump to order wp without the map
  if(perf&&msg==WM_APP+84){DumpVar(uint32_t(wp));return 1;}   // tests: a VM variable and what it points at
  if(perf&&msg==WM_APP+85){DumpElem(uint32_t(wp),int(HIWORD(lp)),int(LOWORD(lp)));return 1;}   // tests: one element of a VM array
  if(perf&&msg==WM_APP+83){bool ok=ChronicleMoveTo(int(wp),int(lp));if(logFile){int x=0,y=0,mx=0,my=0;ChroniclePosition(&x,&y,&mx,&my);fprintf(logFile,"chronicle_moved ok=%d at=%d,%d max=%d,%d\n",ok,x,y,mx,my);fflush(logFile);}return 1;}   // tests: put the chronicle at x,y
  if((fcOpen||blOpen)&&FCInputMessage(msg))return 1;
  if(ConfigButtonMessage(h,msg,wp,lp))return 1;
  if(msg==WM_DRAWITEM&&wp==QUALITY_ID&&lp){DrawQualityButton((const DRAWITEMSTRUCT*)lp);return 1;}
  if(msg==WM_COMMAND&&LOWORD(wp)==QUALITY_ID&&HIWORD(wp)==BN_CLICKED&&(HWND)lp==qualityButton){ToggleQuality();SetFocus(h);return 1;}
  if(msg==WM_DRAWITEM&&wp==REVIEW_BUTTON_ID&&lp){DrawReviewButton((const DRAWITEMSTRUCT*)lp);return 1;}
  if(msg==WM_COMMAND&&LOWORD(wp)==REVIEW_BUTTON_ID&&HIWORD(wp)==BN_CLICKED&&(HWND)lp==reviewButton){ToggleReview();SyncReviewButton();InvalidateRect(reviewButton,nullptr,FALSE);UpdateWindow(reviewButton);SetFocus(h);return 1;}
  if((msg==WM_COMMAND&&LOWORD(wp)==0x7e43)||((msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN)&&wp==VK_F11)){if(msg==WM_COMMAND||!(lp&(1L<<30)))OpenFlowChart();return 1;}
  if(msg==WM_COMMAND&&LOWORD(wp)==REVIEW_ID){ToggleReview();return 1;}
  if((msg==WM_KEYDOWN||msg==WM_SYSKEYDOWN)&&wp==VK_F10&&(GetKeyState(VK_CONTROL)&0x8000)){if(!(lp&(1L<<30)))ToggleReview();return 1;}
  if(msg==WM_WINDOWPOSCHANGING)return 0;
  if(msg==WM_KEYDOWN&&wp==VK_F4){if(!(lp&(1L<<30)))Mode(1);return 1;}
  // the window menu's 「전체 화면」/「창 모드」 (40002/40003) as F4/Alt+Enter: the engine's own handler only stretched the window
  // to the screen, title and menu kept (11-25, the user: 「게임 프로그램 상단의 전체 화면을 누르면 옵션의 전체 화면과 달리」)
  if(msg==WM_COMMAND&&(LOWORD(wp)==40002||LOWORD(wp)==40003)){Mode(LOWORD(wp)==40002);return 1;}
  // the title bar's maximize button (and a double click on the title bar) is the same full screen: Windows' own maximize
  // kept the title bar and menu (11-25, the user: 「우측 상단 전체화면 아이콘을 클릭하면 이렇게 되어버려」)
  if(msg==WM_SYSCOMMAND&&(wp&0xFFF0)==SC_MAXIMIZE){Mode(1);return 1;}
  if(msg==WM_SYSKEYDOWN&&wp==VK_RETURN){if(!(lp&(1L<<30)))Mode(0);return 1;}
 }
 return oldLayout(h,msg,wp,lp);
}

// Isolated QA only: restore both VM globals before returning; no user save record is edited.
static void ProbeReview(){
 if(!reviewProbe||!titleReady)return;static bool done=false;if(done)return;done=true;int failures=0,checks=0;
 auto check=[&](bool ok,const char*name){checks++;if(!ok)failures++;if(logFile){fprintf(logFile,"review_probe %s %s\n",name,ok?"PASS":"FAIL");fflush(logFile);}};
 int count=*(int*)0x4f3a6c;auto table=*(Variable**)0x5123b0;
 if(count<0||count>20000||!table){check(false,"table_bounds");return;}
 std::vector<Variable> records(table,table+count);unsigned char seen[40000];memcpy(seen,(void*)0x4e9e20,sizeof(seen));
 check(reviewMenu&&GetMenuState(reviewMenu,REVIEW_ID,MF_BYCOMMAND)!=UINT(-1),"native_menu_exists");
 check(SetReview(false),"disable_initial");SendMessageW(Game(),WM_COMMAND,REVIEW_ID,0);
 check(reviewEnabled,"menu_command_enables");check((GetMenuState(reviewMenu,REVIEW_ID,MF_BYCOMMAND)&MF_CHECKED)!=0,"menu_checked");
 wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\review-unlock.enabled",root);check(GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES,"enable_persisted");
 for(auto id:reviewIds){Variable request{id,0,0,0};short cache=0;auto a=((VarFn)0x41c130)(&request,&cache);auto b=((VarHashFn)0x41c230)(id);check(a&&b&&a->value==1&&b->value==1&&a->type==0&&a->scope==0,"flag_read_virtual");auto w=((VarFn)0x41c310)(&request,&cache);check(w&&w->value==1,"flag_write_isolated");w->value=0;check(((VarHashFn)0x41c230)(id)->value==1,"direct_virtual_write_isolated");}
 // Test the real patched syscall entries with a private synthetic VM argument stack.
 uintptr_t oldTask=*(uintptr_t*)0x56e1a4,oldVm=*(uintptr_t*)0x56e1a8;int task[16]{},vm[16]{};Variable stack[64]{};char str[272]{};strcpy_s(str+12,260,"__REVIEW_PROBE_UNSEEN_8EAD91.rct");task[2]=1;vm[4]=64;vm[9]=(int)stack;stack[0]={0,2,3,(int)str};
 *(uintptr_t*)0x56e1a4=(uintptr_t)task;*(uintptr_t*)0x56e1a8=(uintptr_t)vm;
 ((VoidFn)0x420390)();bool getOk=task[2]==2&&stack[1].value==1&&stack[1].type==0&&stack[1].scope==3;task[2]=1;
 ((VoidFn)0x420260)();bool setOk=task[2]==2&&stack[1].value==0;task[2]=1;reviewEnabled=false;((VoidFn)0x420390)();bool offOk=task[2]==2&&stack[1].value==0;reviewEnabled=true;
 *(uintptr_t*)0x56e1a4=oldTask;*(uintptr_t*)0x56e1a8=oldVm;
 check(getOk,"cg_query_unlocked_vm_return");check(setOk,"cg_write_suppressed_vm_return");check(offOk,"cg_query_off_original");
 SendMessageW(Game(),WM_COMMAND,REVIEW_ID,0);check(!reviewEnabled,"menu_command_disables");check(!(GetMenuState(reviewMenu,REVIEW_ID,MF_BYCOMMAND)&MF_CHECKED),"menu_unchecked");check(GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES,"disable_persisted");
 for(auto id:reviewIds){Variable request{id,0,0,0};auto a=((VarFn)0x41c130)(&request,nullptr),b=oldVarFind(&request,nullptr);check(a==b&&((VarHashFn)0x41c230)(id)==oldVarHash(id),"disabled_reads_original");}
 check(*(int*)0x4f3a6c==count&&memcmp(records.data(),*(void**)0x5123b0,count*sizeof(Variable))==0,"completion_table_unchanged");check(memcmp(seen,(void*)0x4e9e20,sizeof(seen))==0,"cg_table_unchanged");
 BYTE keyboard[256],pressed[256];GetKeyboardState(keyboard);memcpy(pressed,keyboard,256);pressed[VK_CONTROL]=0x80;SetKeyboardState(pressed);
 SendMessageW(Game(),WM_SYSKEYDOWN,VK_F10,0);check(reviewEnabled,"ctrl_f10_system_key_enables");SendMessageW(Game(),WM_SYSKEYDOWN,VK_F10,1L<<30);check(reviewEnabled,"ctrl_f10_repeat_no_toggle");SendMessageW(Game(),WM_KEYDOWN,VK_F10,0);check(!reviewEnabled,"ctrl_f10_key_disables");SetKeyboardState(keyboard);

 if(logFile){fprintf(logFile,"review_probe_result checks=%d failures=%d state_off=%d\n",checks,failures,!reviewEnabled);fflush(logFile);}
}

static void ProbeInput(){
 if(!inputProbe||!titleReady)return;static bool done=false;if(done)return;done=true;int checks=0,failures=0;
 auto check=[&](bool ok,const char*n){checks++;if(!ok)failures++;if(logFile){fprintf(logFile,"input_probe %s %s\n",n,ok?"PASS":"FAIL");fflush(logFile);}};
 auto testMode=[&](int mode){
  Mode(mode);auto v=Viewport(Game());int x=640,y=348;
  LPARAM physical=MAKELPARAM(v.x+(int)ceil(double(x)*v.w/800),v.y+(int)ceil(double(y)*v.h/600));
  int oldx=*(int*)0x4e980c,oldy=*(int*)0x4e9808;oldInput(Game(),WM_MOUSEMOVE,0,physical);
  check(*(int*)0x4e980c==oldx&&*(int*)0x4e9808==oldy,"baseline_physical_move_rejected");
  SendMessageW(Game(),WM_MOUSEMOVE,0,physical);
  check(*(int*)0x4e980c==x&&*(int*)0x4e9808==y,"physical_move_reaches_logical_button");
  SendMessageW(Game(),WM_LBUTTONDOWN,MK_LBUTTON,physical);
  check(*(unsigned char*)(0x4e9afc+0x82)!=0,"left_button_down_recorded");
  SendMessageW(Game(),WM_LBUTTONUP,0,physical);
  check(*(unsigned char*)(0x4e9afc+0x82)==0,"left_button_up_recorded");
  if(v.x>0){SendMessageW(Game(),WM_MOUSEMOVE,0,MAKELPARAM(2,100));check(*(int*)0x4e980c==x&&*(int*)0x4e9808==y,"letterbox_rejected");}
 };
 forceStartupFullscreen=false;testMode(0);testMode(1);
 if(logFile){fprintf(logFile,"input_probe_result checks=%d failures=%d\n",checks,failures);fflush(logFile);}
}


static void ProbeConfig(){
 if(!configProbe||!titleReady)return;static int phase=0,checks=0,failures=0,tries=0,settle=0;if(phase>=6)return;
 auto check=[&](bool ok,const char*name){checks++;if(!ok)failures++;if(logFile){fprintf(logFile,"config_probe %s %s\n",name,ok?"PASS":"FAIL");fflush(logFile);}};
 auto mouse=[&](UINT msg,int x,int y,WPARAM state=0){auto v=Viewport(Game());LPARAM lp=MAKELPARAM(v.x+(int)ceil(double(x)*v.w/800),v.y+(int)ceil(double(y)*v.h/600));SendMessageW(Game(),msg,state,lp);};
 if(phase==0){if(settle++<3)return;check(!ReviewButtonWanted(),"hidden_on_title");SendMessageW(Game(),WM_ACTIVATEAPP,TRUE,0);SendMessageW(Game(),WM_ACTIVATE,WA_ACTIVE,0);SendMessageW(Game(),WM_SETFOCUS,0,0);mouse(WM_MOUSEMOVE,640,430);mouse(WM_LBUTTONDOWN,640,430,MK_LBUTTON);phase=1;return;}
 if(phase==1){mouse(WM_LBUTTONUP,640,430);phase=2;return;}
 if(phase==2){
  if(!ReviewButtonWanted()&&tries++<7){if(tries==2){probeShots=0;SendMessageW(Game(),WM_KEYDOWN,VK_F9,0);SendMessageW(Game(),WM_KEYUP,VK_F9,0);}if(logFile){fprintf(logFile,"config_probe_wait mx=%d my=%d left=%d focus=%p\n",*(int*)0x4e980c,*(int*)0x4e9808,*(unsigned char*)(0x4e9afc+0x82),GetFocus());fflush(logFile);}return;}
  check(ReviewButtonWanted(),"real_config_script_sets_flag");
  check(reviewButton&&(GetWindowLongW(reviewButton,GWL_STYLE)&WS_VISIBLE),"config_button_exists_visible_style");
  if(!reviewButton){phase=5;return;}
  RECT rect{};GetClientRect(reviewButton,&rect);POINT pt{rect.right/2,rect.bottom/2};
  SetReview(false);int flags=*(unsigned char*)(0x4e9afc+0x82),mx=*(int*)0x4e980c,my=*(int*)0x4e9808;
  SendMessageW(reviewButton,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(pt.x,pt.y));SendMessageW(reviewButton,WM_LBUTTONUP,0,MAKELPARAM(pt.x,pt.y));
  check(reviewEnabled,"child_mouse_click_enables");check(flags==*(unsigned char*)(0x4e9afc+0x82)&&mx==*(int*)0x4e980c&&my==*(int*)0x4e9808,"child_click_not_delivered_to_game_input");
  SendMessageW(reviewButton,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(pt.x,pt.y));SendMessageW(reviewButton,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(rect.right+20,rect.bottom+20));SendMessageW(reviewButton,WM_LBUTTONUP,0,MAKELPARAM(rect.right+20,rect.bottom+20));check(reviewEnabled,"drag_release_outside_does_not_toggle");check(GetFocus()!=reviewButton,"drag_cancel_focus_returned");
  SendMessageW(reviewButton,WM_KEYDOWN,VK_SPACE,0);SendMessageW(reviewButton,WM_KEYUP,VK_SPACE,0);check(!reviewEnabled,"child_keyboard_space_disables");
  HDC dc=GetDC(reviewButton);HGDIOBJ f=SelectObject(dc,reviewFont);SIZE size{};const wchar_t* text=L"모든 콘텐츠 개방  ·  현재 꺼짐";GetTextExtentPoint32W(dc,text,(int)wcslen(text),&size);SelectObject(dc,f);ReleaseDC(reviewButton,dc);check(size.cx<rect.right-12&&size.cy<rect.bottom,"korean_label_fits_button");
  mouse(WM_MOUSEMOVE,760,580);mouse(WM_RBUTTONDOWN,760,580,MK_RBUTTON);phase=3;return;
 }
 if(phase==3){mouse(WM_RBUTTONUP,760,580);phase=4;tries=0;return;}
 if(phase==4){if(ReviewButtonWanted()&&tries++<5)return;check(!ReviewButtonWanted(),"config_exit_clears_flag");check(!(GetWindowLongW(reviewButton,GWL_STYLE)&WS_VISIBLE),"button_hidden_after_config");phase=5;}
 if(phase==5){SetReview(false);if(logFile){fprintf(logFile,"config_probe_result checks=%d failures=%d\n",checks,failures);fflush(logFile);}phase=6;}
}

static BOOL WINAPI WindowShow(HWND h,int cmd){if(probe&&h==Game())cmd=SW_HIDE;return ShowWindow(h,cmd);}
#include "scaled_present.inc"
#include "defer.inc"
// Review fix (H2): after a lost device the shadows live only in VRAM (pixels empty, b.pixels null), and with gpuOn off the CPU
// blits (Get -> Nearest, Copy, Blend) would write through those null pointers, while the canvas child kept covering the GDI
// picture. Here, between operations (the Present hook, where the LRU eviction also runs), drop the canvas and every shadow
// through the GPU branch of ForgetShadow (cancel the decode, no CPU join; the batch is already empty so nothing is flushed),
// then leave gpuOn off: Get rebuilds each shadow from its 1x bitmap on the CPU path and 4x art returns as pictures load again.
// RECON_OFF=lossfix keeps the old behaviour (only gpuOn=false).
static void HandleGpuLoss(HWND hwnd){
 gpuLostPending=false;
 if(Off(OFF_LOSSFIX)){if(logFile){fprintf(logFile,"gpu_lost_fallback off=1\n");fflush(logFile);}return;}
 LONGLONG t0=Now();size_t n=shadows.size();
 GpuDropAfterLoss();
 std::vector<Bitmap*> keys;keys.reserve(n);for(auto&v:shadows)keys.push_back(v.first);
 gpuOn=true;for(auto*k:keys)ForgetShadow(k);gpuOn=false;
 gpuPool.clear();gpuPoolBytes=0;
 for(auto&a:assets)a.second.hd=false;
 outputCache.source=nullptr;outputCache.revision=0;
 if(hwnd)InvalidateRect(hwnd,nullptr,FALSE);
 if(logFile){fprintf(logFile,"gpu_lost_fallback shadows=%zu left=%zu ms=%.1f\n",n,shadows.size(),Ms(t0));fflush(logFile);}
}
static int WINAPI Present(HDC dc,int dx,int dy,int dw,int dh,int sx,int sy,int sw,int sh,const void* bits,const BITMAPINFO* info,UINT usage,DWORD rop){Init();Bitmap* b=*(Bitmap**)0x56a6a8;HWND hwnd=WindowFromDC(dc);if(probe&&logFile){fprintf(logFile,"present attempt hwnd=%p game=%p bits=%p main=%p valid=%d\n",hwnd,Game(),bits,b?b->pixels:nullptr,Valid(b));LogFlush();}if(!Valid(b)||bits!=b->pixels||hwnd!=Game())return StretchDIBits(dc,dx,dy,dw,dh,sx,sy,sw,sh,bits,info,usage,rop);
 HitchFrame();FinishFrame();if(cproto::Covered()||(flowFast.value!=0&&fcCover)){frames++;return dh;}   // covered by 연표 or fast-jump cover
 LARGE_INTEGER t0,t1;QueryPerformanceCounter(&t0);nesting++;Shadow*s=nullptr;try{s=Get(b,{0,0,b->w,b->h},true);}catch(const std::bad_alloc&){}nesting--;auto tget=Now();auto v=Viewport(hwnd);RECT cr{};GetClientRect(hwnd,&cr);
 int x=v.x+MulDiv(dx,v.w,800),y=v.y+MulDiv(dy,v.h,600),w=MulDiv(dw,v.w,800),h=MulDiv(dh,v.h,600);
 int result=dh;
 if(gpuOn&&s&&s->gMain.Valid()&&rop==SRCCOPY&&GpuPresentFrame(hwnd,x,y,w,h,sx,sy,sw,sh,s->gMain,NativeShown())){
  result=dh;
 }else{
  if(gpuLostPending){bool fix=!Off(OFF_LOSSFIX);HandleGpuLoss(hwnd);if(fix){nesting++;s=nullptr;try{s=Get(b,{0,0,b->w,b->h},true);}catch(const std::bad_alloc&){}nesting--;}}
  HBRUSH black=(HBRUSH)GetStockObject(BLACK_BRUSH);RECT bars[4]={{0,0,v.x,cr.bottom},{v.x+v.w,0,cr.right,cr.bottom},{0,0,cr.right,v.y},{0,v.y+v.h,cr.right,cr.bottom}};for(auto& r:bars)if(r.right>r.left&&r.bottom>r.top)FillRect(dc,&r,black);
  SetStretchBltMode(dc,HALFTONE);SetBrushOrgEx(dc,0,0,nullptr);
  if(gpuOn&&s&&s->gMain.Valid()){GpuReadback(s->gMain,s->pixels,s->b.pitch);s->b.pixels=s->pixels.data();}
  if(s&&!s->pixels.empty()&&ScaledPresent(dc,x,y,w,h,sx,sy,sw,sh,s,usage,rop,&result)){}else if(s&&!s->pixels.empty())result=StretchDIBits(dc,x,y,w,h,sx*4,sy*4,sw*4,sh*4,s->pixels.data(),&s->info,usage,rop);else result=StretchDIBits(dc,x,y,w,h,sx,sy,sw,sh,bits,info,usage,rop);
 }
 QueryPerformanceCounter(&t1);if(hitch)hGdiMs+=1000.0*(t1.QuadPart-tget)/freq.QuadPart;if(perf&&logFile){fprintf(logFile,"perf_present seq=%u total_ms=%.3f sync_ms=%.3f gdi_ms=%.3f nearest_ms=%.3f decode_ms=%.3f compose_ms=%.3f assets=%llu blits=%llu\n",++pPresent,1000.0*(t1.QuadPart-t0.QuadPart)/freq.QuadPart,1000.0*(tget-t0.QuadPart)/freq.QuadPart,1000.0*(t1.QuadPart-tget)/freq.QuadPart,pNearest,pDecode,pCompose,loads,blits);
   {double by[5]{};int n[5]{};const char*kinds="CSAMT";for(auto&e:blitStats){int k=int(strchr(kinds,e.kind)-kinds);by[k]+=e.ms;n[k]++;}std::sort(blitStats.begin(),blitStats.end(),[](const BlitStat&p,const BlitStat&q){return p.ms>q.ms;});
    fprintf(logFile,"perf_blits C=%d/%.2f S=%d/%.2f A=%d/%.2f M=%d/%.2f T=%d/%.2f top=",n[0],by[0],n[1],by[1],n[2],by[2],n[3],by[3],n[4],by[4]);for(size_t i=0;i<blitStats.size()&&i<6;i++)fprintf(logFile,"%c:%dx%d:%.2f ",blitStats[i].kind,blitStats[i].w,blitStats[i].h,blitStats[i].ms);fprintf(logFile,"\n");blitStats.clear();}
   fflush(logFile);hDecodeDone+=pDecode;hNearestDone+=pNearest;hComposeDone+=pCompose;pNearest=pDecode=pCompose=0;}if(frames==1||frames%600==0)CrashlogInstall();frames++;if(logFile&&(frames==1||frames%300==0)){fprintf(logFile,"frame=%llu assets=%llu blits=%llu memory=%llu fallback_pixels=%llu present_ms=%.2f physical=%dx%d gpu=%d\n",frames,loads,blits,used,fallbackPixels,1000.0*(t1.QuadPart-t0.QuadPart)/freq.QuadPart,cr.right,cr.bottom,int(gpuOn));if(hCancelFreed!=hCancelFreedLogged){hCancelFreedLogged=hCancelFreed;fprintf(logFile,"decode_cancel_freed total=%llu\n",hCancelFreed);}fflush(logFile);}
 // LRU eviction is only between operations; live local Shadow pointers are never evicted.
 while(!gpuOn&&used>768ull*1024*1024&&shadows.size()>1){auto victim=shadows.end();for(auto it=shadows.begin();it!=shadows.end();++it)if(it->first!=b&&!HasAlt(it->second.get())&&!it->second->job&&(victim==shadows.end()||it->second->age<victim->second->age))victim=it;if(victim==shadows.end())break;ForgetShadow(victim->first);}return result;}
static void DumpProbe(Bitmap*b){if(perf)return;if(GetEnvironmentVariableW(L"RECON_FLOW_PROBE",nullptr,0)&&(flowMark.value<=0||probeShots>=1||GetTickCount64()-flowArriveTick<2500))return;if(!probe||(loads==0&&!GetEnvironmentVariableW(L"RECON_FLOW_PROBE",nullptr,0))||probeShots>=12||GetTickCount64()-probeTime<2000)return;probeTime=GetTickCount64();SettleAll();auto s=Get(b,{0,0,b->w,b->h},true);if(!s)return;
 if(gpuOn&&s->gMain.Valid()){GpuReadback(s->gMain,s->pixels,s->b.pitch);s->b.pixels=s->pixels.data();}
 wchar_t dir[MAX_PATH],path[MAX_PATH];swprintf_s(dir,L"%s\\qa",root);CreateDirectoryW(dir,nullptr);swprintf_s(path,L"%s\\probe-%02u.bmp",dir,probeShots++);FILE*f=nullptr;if(_wfopen_s(&f,path,L"wb")||!f)return;BITMAPFILEHEADER head{};head.bfType=0x4d42;head.bfOffBits=sizeof(head)+sizeof(BITMAPINFOHEADER);head.bfSize=head.bfOffBits+DWORD(s->pixels.size());fwrite(&head,sizeof(head),1,f);fwrite(&s->info.bmiHeader,sizeof(BITMAPINFOHEADER),1,f);fwrite(s->pixels.data(),1,s->pixels.size(),f);fclose(f);if(logFile){fprintf(logFile,"probe shot=%u assets=%llu blits=%llu memory=%llu\n",probeShots,loads,blits,used);fflush(logFile);}}
using RenderFn=void(__cdecl*)();static RenderFn oldRender;static void __cdecl Render(){ApplyCG();oldRender();SyncReviewButton();SyncQualityButton();SyncConfigButtons();if(probe){Bitmap*b=*(Bitmap**)0x56a6a8;if(Valid(b)){nesting++;try{DumpProbe(b);}catch(const std::bad_alloc&){}nesting--;}}}
static void ProbeCoordinates(){ int failures=0;for(int x=0;x<800;x++){POINT p{x,200};ToScreen(Game(),&p);ToClient(Game(),&p);if(p.x!=x||p.y!=200)failures++;}for(int y=0;y<600;y++){POINT p{200,y};ToScreen(Game(),&p);ToClient(Game(),&p);if(p.x!=200||p.y!=y)failures++;}if(logFile){auto v=Viewport(Game());fprintf(logFile,"probe coordinates samples=1400 failures=%d viewport=%d,%d,%d,%d\n",failures,v.x,v.y,v.w,v.h);fflush(logFile);}
 // the chronicle's drag box exactly as the engine builds it (0x42ccca): ClientToScreen(0,0) + (800-1, 600-1)
 {POINT o{0,0};ToScreen(Game(),&o);RECT e{o.x,o.y,o.x+799,o.y+599};ClipToGame(&e);auto v=Viewport(Game());POINT s{v.x,v.y};ClientToScreen(Game(),&s);if(logFile){fprintf(logFile,"probe clip expected=%ld,%ld,%ld,%ld\n",s.x,s.y,s.x+v.w,s.y+v.h);fflush(logFile);}}
}
static void ProbeAssets(){
 const char* names[]={"title1_off.rct","title1_on.rct","title1_push.rct","title2_off.rct","title2_on.rct","title2_push.rct","title3_off.rct","title3_on.rct","title3_push.rct","bg_140b.rct","bg_240d.rct","bg_431a.rct","ev114.rct"};
 if(!probeNative)for(auto n:names){Bitmap*a=LoadDirect(n);Bitmap*b=((Bitmap*(__cdecl*)(int,int,int))0x43b140)(a->w,a->h,0);Box box{0,0,a->w,a->h};Copy(a,&box,b,&box);auto sa=shadows.find(a),sb=shadows.find(b);if(gpuOn&&sa!=shadows.end()&&sb!=shadows.end()){GpuReadback(sa->second->gMain,sa->second->pixels,sa->second->b.pitch);GpuReadback(sb->second->gMain,sb->second->pixels,sb->second->b.pitch);}bool ok=sa!=shadows.end()&&sb!=shadows.end()&&sa->second->pixels==sb->second->pixels;if(logFile){fprintf(logFile,"probe asset_copy %s %s\n",n,ok?"PASS":"FAIL");fflush(logFile);}Free(b,0);Free(a,0);}
 if(probeNative){Mode(0);ProbeCoordinates();Mode(1);}ProbeCoordinates();
}
static void CALLBACK ProbeTimer(HWND hwnd,UINT,UINT_PTR,DWORD){if(perf)return;SettleAll();ProbeExactCompare();Bitmap*b=*(Bitmap**)0x56a6a8;if(!Valid(b)||(!loads&&!GetEnvironmentVariableW(L"RECON_FLOW_PROBE",nullptr,0)))return;if(reviewProbe)ProbeReview();if(inputProbe)ProbeInput();if(configProbe)ProbeConfig();static bool assetTested=false;if(!assetTested){assetTested=true;if(!GetEnvironmentVariableW(L"RECON_FLOW_PROBE",nullptr,0)&&!reviewProbe&&!inputProbe&&!configProbe)ProbeAssets();}nesting++;try{DumpProbe(b);}catch(const std::bad_alloc&){}nesting--;HDC dc=GetDC(hwnd);if(dc){Present(dc,0,0,800,600,0,0,800,600,b->pixels,b->info,DIB_RGB_COLORS,SRCCOPY);ReleaseDC(hwnd,dc);}if(probeShots>=12&&!configProbe)KillTimer(hwnd,0x4844);}
#include "quality_probe.inc"
// perf op 7, tests only (the opening's thin dark box lines, 10-25): every 24-bit shadow scored for thin dark lines its 1x
// bitmap does not have (4x luma 48 below the 1x pixel under it and 24 below the pixels two rows or columns away); the three
// worst are saved as qa\lines-<n>.bmp (4x) with their 1x bitmap widened (qa\lines-<n>-1x.bmp).
static void ShadowLineAudit(){
 SettleAll();struct Hit{Bitmap*b;Shadow*s;uint64_t n;int x0,y0,x1,y1;};std::vector<Hit> hits;
 for(auto& [b,sp]:shadows){Shadow*s=sp.get();if(!Valid(b)||b->format||s->b.w!=b->w*4||s->b.h!=b->h*4)continue;
  if(gpuOn&&s->gMain.Valid()){GpuReadback(s->gMain,s->pixels,s->b.pitch);s->b.pixels=s->pixels.data();}
  if(s->pixels.empty())continue;
  Hit h{b,s,0,INT_MAX,INT_MAX,-1,-1};const int W=s->b.w,H=s->b.h,P=s->b.pitch;auto L=[&](const unsigned char*p){return (p[0]*29+p[1]*150+p[2]*77)>>8;};
  for(int y=2;y<H-2;y++){const unsigned char*r=s->pixels.data()+size_t(y)*P;const unsigned char*r1=b->pixels+size_t(y>>2)*b->pitch;
   for(int x=2;x<W-2;x++){int l4=L(r+x*3),l1=L(r1+(x>>2)*3);if(l4>l1-48)continue;
    int up=L(r-2*P+x*3),dn=L(r+2*P+x*3),lf=L(r+(x-2)*3),rt=L(r+(x+2)*3);
    if((l4<std::min(up,dn)-24)||(l4<std::min(lf,rt)-24)){h.n++;h.x0=std::min(h.x0,x);h.y0=std::min(h.y0,y);h.x1=std::max(h.x1,x);h.y1=std::max(h.y1,y);}}}
  if(h.n)hits.push_back(h);}
 std::sort(hits.begin(),hits.end(),[](const Hit&a,const Hit&b){return a.n>b.n;});
 Bitmap*screen=*(Bitmap**)0x56a6a8;
 for(size_t i=0;i<hits.size();i++){auto&h=hits[i];auto a=assets.find(h.b);
  if(logFile){fprintf(logFile,"lines_audit rank=%zu bitmap=%p %dx%d screen=%d asset=%s hd=%d blank=%d mask=%d lines=%llu box=%d,%d,%d,%d\n",i,(void*)h.b,h.b->w,h.b->h,int(h.b==screen),a!=assets.end()?a->second.name.c_str():"-",a!=assets.end()?int(a->second.hd):-1,int(h.s->blank),int(h.b->mask!=nullptr),(unsigned long long)h.n,h.x0,h.y0,h.x1,h.y1);fflush(logFile);}
  if(i<3){wchar_t path[MAX_PATH];auto save=[&](const wchar_t*suffix,const unsigned char*p,int w,int hh,int pitch){swprintf_s(path,L"%s\\qa\\lines-%zu%s.bmp",root,i,suffix);FILE*f=nullptr;if(_wfopen_s(&f,path,L"wb")||!f)return;
    int stride=(w*3+3)&~3;BITMAPFILEHEADER fh{0x4d42,DWORD(54+size_t(stride)*hh),0,0,54};BITMAPINFOHEADER ih{sizeof(BITMAPINFOHEADER),w,-hh,1,24,BI_RGB};fwrite(&fh,sizeof fh,1,f);fwrite(&ih,sizeof ih,1,f);
    std::vector<unsigned char> row(stride,0);for(int y=0;y<hh;y++){memcpy(row.data(),p+size_t(y)*pitch,size_t(w)*3);fwrite(row.data(),1,stride,f);}fclose(f);};
   save(L"",h.s->pixels.data(),h.s->b.w,h.s->b.h,h.s->b.pitch);save(L"-1x",h.b->pixels,h.b->w,h.b->h,h.b->pitch);}}
 if(logFile){fprintf(logFile,"lines_audit done shadows=%zu with_lines=%zu\n",shadows.size(),hits.size());fflush(logFile);}}
// perf only (10-27, the new 연표 reads the 연표 script's arrays): a VM variable's record and the memory its value points at
static bool Readable(const void*p,size_t n){MEMORY_BASIC_INFORMATION mi{};if(!p||!VirtualQuery(p,&mi,sizeof(mi))||mi.State!=MEM_COMMIT||(mi.Protect&(PAGE_NOACCESS|PAGE_GUARD)))return false;
 return (const char*)p+n<=(const char*)mi.BaseAddress+mi.RegionSize;}
static void DumpMem(const char*tag,const void*p,int n){if(!Readable(p,size_t(n)))return;const unsigned char*b=(const unsigned char*)p;char line[700];int k=0;
 for(int i=0;i<n;i++)k+=sprintf_s(line+k,sizeof(line)-k,"%02x%s",b[i],i%4==3?" ":"");fprintf(logFile,"  %s %p %s\n",tag,p,line);}
static void DumpVar(uint32_t h){if(!logFile)return;Variable*v=oldVarHash?oldVarHash(h&0xffffffffu):nullptr;if(!v){fprintf(logFile,"var %08x none\n",h);fflush(logFile);return;}
 fprintf(logFile,"var %08x at=%p type=%u scope=%u value=%08x\n",h,(void*)v,v->type,v->scope,(unsigned)v->value);
 const void* p=(const void*)(uintptr_t)(unsigned)v->value;if(Readable(p,96)){DumpMem("value",p,96);for(int i=5;i<8;i++){const void* q=((const void*const*)p)[i];char t[16];sprintf_s(t,"elem%d",i-5);DumpMem(t,q,96);}}
 fflush(logFile);}
// perf only: element (r, c) of a VM array (header: 5 dwords, dims at 3 and 4, then the elements row by row) and, for a
// string array, the string object it points at
static void DumpElem(uint32_t h,int r,int c){if(!logFile||!oldVarHash)return;Variable*v=oldVarHash(h);const int*p=v?(const int*)(uintptr_t)(unsigned)v->value:nullptr;
 if(!Readable(p,20)){fprintf(logFile,"elem %08x unreadable\n",h);fflush(logFile);return;}int d0=p[3],d1=p[4];size_t i=size_t(r)*size_t(d1)+size_t(c);
 fprintf(logFile,"elem %08x [%d][%d] dims=%d,%d type=%u\n",h,r,c,d0,d1,v->type);if(!Readable(p+5+i,4)){fflush(logFile);return;}fprintf(logFile,"  raw=%08x\n",unsigned(p[5+i]));
 if(v->type==5){const void*s=(const void*)(uintptr_t)unsigned(p[5+i]);DumpMem("str",s,96);if(Readable(s,16)){for(int k=0;k<4;k++){const void*q=((const void*const*)s)[k];char t[16];sprintf_s(t,"str.ptr%d",k);DumpMem(t,q,64);}}}
 fflush(logFile);}
static void PerfCommand(HWND hwnd,WPARAM op){
 if(op==213){LoadfixTest();return;}   // 1.4 loadfix.inc: 2 GB 위 묶음으로 0x41d580
 if(op>=200&&op<220){SeedOp(int(op));return;}   // 1.4 seedjump.inc: 200 같음 시험 저장, 201/202 씨앗 켬/끔, 203 상태
 if(op==7){ShadowLineAudit();return;}
 if(op==8||op==9){testNoStage2=op==8;if(logFile){fprintf(logFile,"test_nostage2 %d\n",int(testNoStage2));fflush(logFile);}return;}   // review tests: the slow way on/off
 if(op==6){ProbeVariantMask();return;}
 if(op==5||op==4){dumpLayers=true;dumpLayers4k=op==4;return;}   // defer.inc: the next frame's sources at 1x (4: and their 4x)
 if(op>=100&&op<200){if(logFile){fprintf(logFile,"hitch_mark %d frame=%u\n",int(op)-100,hFrames);fflush(logFile);}return;}   // tests: phase marks for hitch.inc
 if(op>=10&&op<100){CaptureQuality(unsigned(op)-10);return;}
 if(op==1||op==2){Mode(op==1);return;}
 Bitmap*b=*(Bitmap**)0x56a6a8;if(!Valid(b))return;
 if(op==3){HDC screen=GetDC(hwnd);HDC dc=CreateCompatibleDC(screen);BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),4096,-2160,1,32,BI_RGB};void* p=nullptr;HBITMAP bm=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&p,nullptr,0);auto prev=SelectObject(dc,bm);
 auto v=Viewport(hwnd);auto s=Get(b,{0,0,b->w,b->h},true);if(gpuOn&&s&&s->gMain.Valid()){GpuReadback(s->gMain,s->pixels,s->b.pitch);s->b.pixels=s->pixels.data();}for(int i=0;i<8;i++){auto t=Now();Get(b,{0,0,b->w,b->h},true);double sync=Ms(t);t=Now();SetStretchBltMode(dc,HALFTONE);int result=0;ScaledPresent(dc,0,0,v.w,v.h,0,0,b->w,b->h,s,DIB_RGB_COLORS,SRCCOPY,&result);GdiFlush();fprintf(logFile,"perf_dib full=%d sync_ms=%.3f gdi_ms=%.3f\n",fullscreen,sync,Ms(t));}SelectObject(dc,prev);DeleteObject(bm);DeleteDC(dc);ReleaseDC(hwnd,screen);fflush(logFile);}
}
#include "text4k.inc"
#include "chronicle_proto.inc"
#include "dwritetext.inc"
#include "backlog.inc"
#include "d2dbacklog.inc"
struct Hook {uintptr_t addr;unsigned len;const unsigned char* expected;void* replacement;void** original;};
#include "hooks.inc"
static bool Install(){
 for(auto& h:hooks)if(memcmp((void*)h.addr,h.expected,h.len))return false;
 void* allocated[64]{};unsigned count=0;uintptr_t pages[64]{};DWORD protections[64]{};unsigned pageCount=0;
 for(auto& h:hooks){if(h.original){auto t=(unsigned char*)VirtualAlloc(nullptr,h.len+5,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE);if(!t){for(unsigned i=0;i<count;i++)VirtualFree(allocated[i],0,MEM_RELEASE);return false;}allocated[count++]=t;memcpy(t,(void*)h.addr,h.len);if(h.addr==0x437ad0)*(int32_t*)(t+3)=int32_t(0x43b400-uintptr_t(t+7));t[h.len]=0xe9;*(int32_t*)(t+h.len+1)=int32_t(h.addr+h.len-uintptr_t(t+h.len+5));*h.original=t;}}
 auto protect=[&](uintptr_t addr){uintptr_t p=addr&~uintptr_t(4095);for(unsigned i=0;i<pageCount;i++)if(pages[i]==p)return true;DWORD old;if(!VirtualProtect((void*)p,4096,PAGE_EXECUTE_READWRITE,&old))return false;pages[pageCount]=p;protections[pageCount++]=old;return true;};
 bool ok=true;for(auto& h:hooks){if(!protect(h.addr)||!protect(h.addr+h.len-1)){ok=false;break;}}if(ok)ok=protect(0x47406c)&&protect(0x412015)&&protect(0x412019)&&*(unsigned char*)0x412015==0xe8&&*(int32_t*)0x412016==int32_t(0x415b70-0x41201a);
 if(!ok){for(unsigned i=0;i<pageCount;i++){DWORD ignored;VirtualProtect((void*)pages[i],4096,protections[i],&ignored);}for(unsigned i=0;i<count;i++)VirtualFree(allocated[i],0,MEM_RELEASE);return false;}
 for(auto& h:hooks){memset((void*)h.addr,0x90,h.len);*(unsigned char*)h.addr=0xe9;*(int32_t*)(h.addr+1)=int32_t(uintptr_t(h.replacement)-h.addr-5);FlushInstructionCache(GetCurrentProcess(),(void*)h.addr,h.len);}
 *(int32_t*)0x412016=int32_t(uintptr_t(HistPos)-0x41201a);   // backlog.inc: $console_hist_pos's call in the syscall switch
 *(void**)0x474150=(void*)FCCreateFile;*(void**)0x474130=(void*)FCDeleteFile;*(void**)0x474134=(void*)FCCopyFile;*(void**)0x47419c=(void*)FCFindFirst;
 oldMciCreate=*(decltype(oldMciCreate)*)0x474214;*(void**)0x474214=(void*)MovieCreate;*(void**)0x474318=(void*)MovieMove;   // movie.inc: MCIWndCreateA·MoveWindow
 *(void**)0x47406c=(void*)Present;*(void**)0x474374=(void*)ToClient;*(void**)0x47425c=(void*)ToScreen;*(void**)0x474270=(void*)ClipToGame;*(void**)0x474260=(void*)Invalidate;*(void**)0x4742d0=(void*)WindowShow;
 if(MovieTrace()){*(void**)0x474234=(void*)MovieTraceSend;*(void**)0x47426c=(void*)MovieTraceDestroy;}   // 1.4 mfmovie.inc 기록(RECON_MOVIE_TRACE)
 if(DwOn())*(void**)0x47402c=(void*)DwTextOut;   // 1.4 dwritetext.inc: TextOutA(4배 글리프의 자리·글자)
 if(GetEnvironmentVariableW(L"RECON_HITCH",nullptr,0)>0){*(void**)0x4740b0=(void*)HitchSleep;*(void**)0x4740e8=(void*)HitchRead;}   // hitch.inc: the game thread's sleeps and file reads
 for(unsigned i=0;i<pageCount;i++){DWORD ignored;VirtualProtect((void*)pages[i],4096,protections[i],&ignored);}return true;}
BOOL WINAPI DllMain(HINSTANCE, DWORD reason,LPVOID reserved){if(reason==DLL_PROCESS_ATTACH){if(!Install())return FALSE;LoadfixApply();}
 if(reason==DLL_PROCESS_DETACH&&reserved){cproto::Abandon();FCAbandon();}   // the game is closing: COM objects are kept, not released under the loader lock
 return TRUE;}



