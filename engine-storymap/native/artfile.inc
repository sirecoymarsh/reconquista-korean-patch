// Reading one 4x art file: JPEG XL (hires-jxl\<key>.jxl) or PNG (hires\<key>.png).
// Turbo optimizations:
// - Direct 4-channel RGBA JXL output via JxlDecoderSetImageOutBuffer (zero row-callback, zero R/B byte swap!)
// - Direct R8 output for 8-bit masks (zero callback!)
// - Per-worker JXL parallel runners (zero global jxlMutex serialization!)
// - Skip IWICFormatConverter when PNG frame already matches target pixel format (e.g. 8bppGray masks / 32bppBGRA)
// - Thread-local IWICImagingFactory for lock-free concurrent PNG decodes
// - Cached file existence / freshness lookup (zero repeated GetFileAttributesExW syscalls)
#define JXL_STATIC_DEFINE
#define JXL_THREADS_STATIC_DEFINE
#include <jxl/decode.h>
#include <jxl/thread_parallel_runner.h>
static void* jxlRunner=nullptr;static std::unordered_set<uint32_t> jxlSkip;static SRWLOCK jxlSkipLock=SRWLOCK_INIT;static int jxlParity=0;
static SRWLOCK artStatLock=SRWLOCK_INIT;
// bit 0 = png exists, bit 1 = jxl current; separate maps for main art and patch art
static std::unordered_map<uint32_t,uint8_t> artStatMain,artStatPatch;

// Shared bounded reentrant Windows Thread Pool for JXL decoding:
// 1 image uses all 12 physical cores (~15 ms); 4 concurrent images share the same 12 threads (zero oversubscription!).
struct JxlSharedPool {
 PTP_POOL pool=nullptr;TP_CALLBACK_ENVIRON env{};int maxThreads=0;SRWLOCK initLock=SRWLOCK_INIT;
 bool Ensure(){
  if(pool)return true;
  AcquireSRWLockExclusive(&initLock);
  if(!pool){
   int hw=int(std::thread::hardware_concurrency());
   maxThreads=std::clamp(hw/2,4,12);
   pool=CreateThreadpool(nullptr);
   if(pool){
    SetThreadpoolThreadMaximum(pool,DWORD(maxThreads));
    SetThreadpoolThreadMinimum(pool,2);
    InitializeThreadpoolEnvironment(&env);
    SetThreadpoolCallbackPool(&env,pool);
   }
  }
  ReleaseSRWLockExclusive(&initLock);
  return pool!=nullptr;
 }
};
static JxlSharedPool jxlSharedPool;
struct JxlCallState {JxlParallelRunFunction fn;void*opaque;std::atomic<uint32_t> next;uint32_t end;};
struct JxlWorkerSlot {JxlCallState*st;size_t idx;};
static void CALLBACK JxlPoolWorkCb(PTP_CALLBACK_INSTANCE,void*ctx,PTP_WORK){
 auto*s=(JxlWorkerSlot*)ctx;auto*st=s->st;
 for(uint32_t v;(v=st->next.fetch_add(1,std::memory_order_relaxed))<st->end;)st->fn(st->opaque,v,s->idx);
}
static JxlParallelRetCode JxlSharedRun(void*runner,void*opaque,JxlParallelRunInit init,JxlParallelRunFunction fn,uint32_t start,uint32_t end){
 auto*p=(JxlSharedPool*)runner;
 uint32_t tasks=end>start?(end-start):0;
 int nw=int(std::min<uint32_t>({tasks,uint32_t(p->maxThreads),12u}));
 if(nw<=1){if(init(opaque,1)!=0)return -1;for(uint32_t v=start;v<end;v++)fn(opaque,v,0);return 0;}
 if(init(opaque,size_t(nw))!=0)return -1;
 JxlCallState st{fn,opaque,{start},end};
 JxlWorkerSlot slots[12]{};PTP_WORK works[12]{};
 for(int i=1;i<nw;i++){
  slots[i]={&st,size_t(i)};
  works[i]=CreateThreadpoolWork(JxlPoolWorkCb,&slots[i],&p->env);
  if(works[i])SubmitThreadpoolWork(works[i]);
 }
 for(uint32_t v;(v=st.next.fetch_add(1,std::memory_order_relaxed))<end;)fn(opaque,v,0);
 for(int i=1;i<nw;i++)if(works[i]){WaitForThreadpoolWorkCallbacks(works[i],FALSE);CloseThreadpoolWork(works[i]);}
 return 0;
}

static IWICImagingFactory* ThreadWic(){
 thread_local Microsoft::WRL::ComPtr<IWICImagingFactory> tw;
 if(!tw){CoInitializeEx(nullptr,COINIT_MULTITHREADED);CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&tw));}
 return tw.Get();
}

struct PngArt {
 Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
 Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
 Microsoft::WRL::ComPtr<IWICFormatConverter> cv;
 IWICBitmapSource* src=nullptr;
 HRESULT Open(const wchar_t*path,UINT w,UINT h,int format,bool bgra32=false){
  IWICImagingFactory* f=ThreadWic();if(!f)return E_FAIL;
  UINT fw=0,fh=0;
  HRESULT hr=f->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&dec);
  if(SUCCEEDED(hr))hr=dec->GetFrame(0,&frame);
  if(SUCCEEDED(hr))hr=frame->GetSize(&fw,&fh);
  if(SUCCEEDED(hr)&&(fw!=w||fh!=h))hr=E_INVALIDARG;
  if(FAILED(hr))return hr;
  WICPixelFormatGUID pf{},want=format?GUID_WICPixelFormat8bppGray:(bgra32?GUID_WICPixelFormat32bppBGRA:GUID_WICPixelFormat24bppBGR);
  if(SUCCEEDED(frame->GetPixelFormat(&pf))&&IsEqualGUID(pf,want)){src=frame.Get();return S_OK;}
  hr=f->CreateFormatConverter(&cv);
  if(SUCCEEDED(hr))hr=cv->Initialize(frame.Get(),want,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
  if(SUCCEEDED(hr))src=cv.Get();
  return hr;
 }
 HRESULT Copy(std::vector<unsigned char>&target,int pitch){return src?src->CopyPixels(nullptr,UINT(pitch),UINT(target.size()),target.data()):E_FAIL;}
 HRESULT CopyTo(unsigned char*target,int pitch,size_t size){return src?src->CopyPixels(nullptr,UINT(pitch),UINT(size),target):E_FAIL;}
};

struct JxlArt {
 std::vector<uint8_t> data;JxlDecoder*dec=nullptr;int ch=3;
 ~JxlArt(){if(dec)JxlDecoderDestroy(dec);}
 bool Open(const wchar_t*path,int w,int h,int channels,JxlParallelRunner run=nullptr,void*ctx=nullptr){
  ch=channels;
  HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
  if(f==INVALID_HANDLE_VALUE)return false;
  LARGE_INTEGER size{};DWORD got=0;bool ok=GetFileSizeEx(f,&size)&&size.QuadPart>0&&size.QuadPart<(256ll<<20);
  if(ok){try{data.resize(size_t(size.QuadPart));}catch(const std::bad_alloc&){ok=false;}}
  if(ok)ok=ReadFile(f,data.data(),DWORD(data.size()),&got,nullptr)&&got==data.size();
  CloseHandle(f);if(!ok)return false;
  bool usePar = (int64_t(w) * int64_t(h) > 131072);
  if(usePar&&!run&&jxlSharedPool.Ensure()){run=JxlSharedRun;ctx=&jxlSharedPool;}
  if(!(dec=JxlDecoderCreate(nullptr)))return false;
  if(usePar&&ctx&&JxlDecoderSetParallelRunner(dec,run,ctx)!=JXL_DEC_SUCCESS)return false;
  if(JxlDecoderSubscribeEvents(dec,JXL_DEC_BASIC_INFO|JXL_DEC_FULL_IMAGE)!=JXL_DEC_SUCCESS||JxlDecoderSetInput(dec,data.data(),data.size())!=JXL_DEC_SUCCESS)return false;
  JxlDecoderCloseInput(dec);
  JxlBasicInfo bi{};
  if(JxlDecoderProcessInput(dec)!=JXL_DEC_BASIC_INFO||JxlDecoderGetBasicInfo(dec,&bi)!=JXL_DEC_SUCCESS)return false;
  return bi.xsize==uint32_t(w)&&bi.ysize==uint32_t(h)&&(channels>=3||bi.num_color_channels==1);
 }
 // Direct zero-callback decode into tightly packed buffer (RGBA 4-ch for GPU R8G8B8A8_UNORM or R8 1-ch for masks!)
 HRESULT FinishDirect(unsigned char*dst,size_t dstSize,int outCh,size_t rowAlign=0){
  if(!dec)return E_FAIL;
  JxlPixelFormat fmt{uint32_t(outCh),JXL_TYPE_UINT8,JXL_NATIVE_ENDIAN,rowAlign};
  bool full=false;
  for(;;){
   JxlDecoderStatus st=JxlDecoderProcessInput(dec);
   if(st==JXL_DEC_NEED_IMAGE_OUT_BUFFER){
    if(JxlDecoderSetImageOutBuffer(dec,&fmt,dst,dstSize)!=JXL_DEC_SUCCESS)return E_FAIL;
   }else if(st==JXL_DEC_FULL_IMAGE)full=true;
   else if(st==JXL_DEC_SUCCESS)return full?S_OK:E_FAIL;
   else return E_FAIL;
  }
 }
 // Legacy 24-bit BGR callback path for CPU fallback
 HRESULT Finish(unsigned char*dst,int pitch){
  if(!dec)return E_FAIL;
  struct Out{unsigned char*dst;size_t pitch,ch;} out{dst,size_t(pitch),size_t(ch)};
  JxlPixelFormat fmt{uint32_t(ch),JXL_TYPE_UINT8,JXL_NATIVE_ENDIAN,0};bool full=false;
  auto row=[](void*o,size_t x,size_t y,size_t n,const void*px){
   auto&t=*(Out*)o;auto s=(const unsigned char*)px;auto d=t.dst+y*t.pitch+x*t.ch;
   if(t.ch==1){memcpy(d,s,n);return;}
   for(size_t i=0;i<n;i++,s+=3,d+=3){d[0]=s[2];d[1]=s[1];d[2]=s[0];}
  };
  for(;;){
   JxlDecoderStatus st=JxlDecoderProcessInput(dec);
   if(st==JXL_DEC_NEED_IMAGE_OUT_BUFFER){if(JxlDecoderSetImageOutCallback(dec,&fmt,row,&out)!=JXL_DEC_SUCCESS)return E_FAIL;}
   else if(st==JXL_DEC_FULL_IMAGE)full=true;else if(st==JXL_DEC_SUCCESS)return full?S_OK:E_FAIL;else return E_FAIL;
  }
 }
};

static bool JxlIsSkipped(uint32_t key){AcquireSRWLockShared(&jxlSkipLock);bool s=jxlSkip.count(key)!=0;ReleaseSRWLockShared(&jxlSkipLock);return s;}
static bool JxlCurrent(uint32_t key,const wchar_t*jxl,const wchar_t*png,bool&pngExists,bool isPatch=false){
 if(JxlIsSkipped(key)){
  WIN32_FILE_ATTRIBUTE_DATA p{};pngExists=GetFileAttributesExW(png,GetFileExInfoStandard,&p)!=0;return false;
 }
 auto& cache=isPatch?artStatPatch:artStatMain;
 {
  AcquireSRWLockShared(&artStatLock);
  auto it=cache.find(key);
  if(it!=cache.end()){uint8_t v=it->second;ReleaseSRWLockShared(&artStatLock);pngExists=(v&1)!=0;return (v&2)!=0;}
  ReleaseSRWLockShared(&artStatLock);
 }
 WIN32_FILE_ATTRIBUTE_DATA j{},p{};
 pngExists=GetFileAttributesExW(png,GetFileExInfoStandard,&p)!=0;
 bool jx=GetFileAttributesExW(jxl,GetFileExInfoStandard,&j)!=0;
 if(jx&&pngExists&&CompareFileTime(&p.ftLastWriteTime,&j.ftLastWriteTime)>0){
  AcquireSRWLockExclusive(&jxlSkipLock);jxlSkip.insert(key);ReleaseSRWLockExclusive(&jxlSkipLock);
  if(logFile){fprintf(logFile,"jxl_stale key=%08x (png is newer)\n",key);}
  jx=false;
 }
 uint8_t v=(pngExists?1:0)|(jx?2:0);
 AcquireSRWLockExclusive(&artStatLock);cache[key]=v;ReleaseSRWLockExclusive(&artStatLock);
 return jx;
}
static void JxlFailed(uint32_t key,const char*stage){
 AcquireSRWLockExclusive(&jxlSkipLock);jxlSkip.insert(key);ReleaseSRWLockExclusive(&jxlSkipLock);
 AcquireSRWLockExclusive(&artStatLock);artStatMain.erase(key);artStatPatch.erase(key);ReleaseSRWLockExclusive(&artStatLock);
 if(logFile){fprintf(logFile,"jxl_error key=%08x stage=%s\n",key,stage);fflush(logFile);}
}
static void JxlParity(uint32_t key,const wchar_t*png,UINT w,UINT h,int format,const std::vector<unsigned char>&got,int pitch){
 if(!parity||!logFile||jxlParity>=8)return;jxlParity++;
 PngArt ref;std::vector<unsigned char> want(got.size());if(FAILED(ref.Open(png,w,h,format))||FAILED(ref.Copy(want,pitch)))return;double se=0;int worst=0;size_t span=size_t(w)*(format?1:3);
 for(UINT y=0;y<h;y++)for(size_t x=0;x<span;x++){int d=int(got[y*size_t(pitch)+x])-int(want[y*size_t(pitch)+x]);se+=double(d)*d;worst=std::max(worst,std::abs(d));}
 double mse=se/(double(span)*h);fprintf(logFile,"perf_jxl_parity key=%08x psnr=%.2f max_diff=%d\n",key,mse>0?10*log10(65025.0/mse):99.0,worst);fflush(logFile);
}
