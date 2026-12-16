// ------------------------------------------------------------------------------------------------ reading ahead (Turbo GPU VRAM Prefetch)
// prefetch.bin: 4x pictures in script order with their 1x sizes.
// In GPU mode: 2 worker threads decode JXL (direct RGBA) / PNG (direct BGRA) AND upload immutable
// ID3D11Texture2D directly to GPU VRAM off the game thread (ID3D11Device::CreateTexture2D is free-threaded!),
// freeing the CPU staging buffer immediately. Lookahead scales to 12 ahead (24 unasked in VRAM).
// Startup UI/Title pre-warm decodes core console & title textures in parallel during process boot.
struct PfEntry {uint32_t key;uint16_t w,h;};
static std::vector<PfEntry> pfSeq;static std::unordered_map<uint32_t,std::vector<uint32_t>> pfPos;static std::unordered_map<uint32_t,uint32_t> pfDims;static int64_t pfCursor=-1;static bool pfTried=false;
struct PrefetchJob {
 uint32_t key=0;int w=0,h=0,pitch=0,format=0;
 bool jxl=false,png=false,started=false,done=false,jxlFailed=false,toGpu=false;
 wchar_t path[MAX_PATH]{},jpath[MAX_PATH]{};
 std::vector<unsigned char> pixels;
 GpuTex gpuTex;
 HRESULT hr=E_PENDING;double ms=0;
};
static SRWLOCK pfLock=SRWLOCK_INIT;static CONDITION_VARIABLE pfWake=CONDITION_VARIABLE_INIT,pfFinished=CONDITION_VARIABLE_INIT;
static std::vector<PrefetchJob*> pfQueue,pfDone;static std::unordered_map<uint32_t,PrefetchJob*> pfLive;static uint64_t pfQueued=0,pfWaits=0,pfTaken=0;
static int pfWorkers=0;

// Low-priority thread pool kept for CPU fallback mode
struct LowPool {PTP_POOL pool=nullptr;TP_CALLBACK_ENVIRON env{};int n=0,priority=THREAD_PRIORITY_BELOW_NORMAL;struct Slot{LowPool*p;int i;PTP_WORK work;} slots[16]{};void*opaque=nullptr;JxlParallelRunFunction fn=nullptr;std::atomic<uint32_t> next{0};uint32_t end=0;};
static LowPool lowPool;
static void CALLBACK LowWork(PTP_CALLBACK_INSTANCE,void*ctx,PTP_WORK){auto*s=(LowPool::Slot*)ctx;auto*p=s->p;SetThreadPriority(GetCurrentThread(),p->priority);for(uint32_t v;(v=p->next.fetch_add(1))<p->end;)p->fn(p->opaque,v,size_t(s->i));}
static JxlParallelRetCode LowRun(void*runner,void*opaque,JxlParallelRunInit init,JxlParallelRunFunction fn,uint32_t start,uint32_t end){auto*p=(LowPool*)runner;if(init(opaque,size_t(p->n))!=0)return -1;if(start>=end)return 0;
 p->opaque=opaque;p->fn=fn;p->next=start;p->end=end;for(int i=0;i<p->n;i++)SubmitThreadpoolWork(p->slots[i].work);for(int i=0;i<p->n;i++)WaitForThreadpoolWorkCallbacks(p->slots[i].work,FALSE);return 0;}
static bool LowStart(LowPool&p,int n,int priority){n=std::clamp(n,1,16);p.priority=priority;if(!(p.pool=CreateThreadpool(nullptr)))return false;SetThreadpoolThreadMaximum(p.pool,DWORD(n));SetThreadpoolThreadMinimum(p.pool,1);InitializeThreadpoolEnvironment(&p.env);SetThreadpoolCallbackPool(&p.env,p.pool);
 for(int i=0;i<n;i++){p.slots[i]={&p,i,CreateThreadpoolWork(LowWork,&p.slots[i],&p.env)};if(!p.slots[i].work)return false;p.n=i+1;}return true;}

static std::atomic<int> decodeActive{0};
static DWORD WINAPI PrefetchWorker(void*){
 SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
 CoInitializeEx(nullptr,COINIT_MULTITHREADED);
 for(;;){
  AcquireSRWLockExclusive(&pfLock);
  while(pfQueue.empty())SleepConditionVariableSRW(&pfWake,&pfLock,INFINITE,0);
  PrefetchJob*j=pfQueue.front();pfQueue.erase(pfQueue.begin());j->started=true;
  ReleaseSRWLockExclusive(&pfLock);
  LONGLONG t=Now();HRESULT hr=E_FAIL;
  if(j->toGpu){
   int ch=j->format?1:4;
   size_t rowBytes=size_t(j->w)*ch;
   std::vector<unsigned char> buf;
   try{buf.resize(rowBytes*size_t(j->h));}catch(const std::bad_alloc&){buf.clear();}
   DXGI_FORMAT fmt=j->format?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM;
   if(!buf.empty()&&j->jxl){
    JxlArt art;
    if(art.Open(j->jpath,j->w,j->h,j->format?1:4,nullptr,nullptr))
     hr=art.FinishDirect(buf.data(),buf.size(),ch,0);
    if(FAILED(hr))j->jxlFailed=true;
   }
   if(!buf.empty()&&FAILED(hr)&&j->png){
    PngArt art;hr=art.Open(j->path,UINT(j->w),UINT(j->h),j->format,true);
    if(SUCCEEDED(hr)){hr=art.CopyTo(buf.data(),int(rowBytes),buf.size());fmt=j->format?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_B8G8R8A8_UNORM;}
   }
   if(SUCCEEDED(hr)){
    j->gpuTex=GpuCreateImmutable(j->w,j->h,fmt,buf.data(),UINT(rowBytes));
    if(!j->gpuTex.Valid())hr=E_FAIL;
   }
  }else{
   try{j->pixels.resize(size_t(j->pitch)*j->h);}catch(const std::bad_alloc&){j->pixels.clear();}
   if(!j->pixels.empty()&&j->jxl){JxlArt art;if(art.Open(j->jpath,j->w,j->h,3,nullptr,nullptr))hr=art.Finish(j->pixels.data(),j->pitch);if(FAILED(hr))j->jxlFailed=true;}
   if(!j->pixels.empty()&&FAILED(hr)&&j->png){PngArt art;hr=art.Open(j->path,UINT(j->w),UINT(j->h),0);if(SUCCEEDED(hr))hr=art.CopyTo(j->pixels.data(),j->pitch,j->pixels.size());}
  }
  j->hr=hr;j->ms=Ms(t);
  AcquireSRWLockExclusive(&pfLock);j->done=true;pfDone.push_back(j);ReleaseSRWLockExclusive(&pfLock);
  WakeAllConditionVariable(&pfFinished);
 }
}

static void PrefetchEnsureWorkers(){
 if(pfWorkers<1){
  if(HANDLE t=CreateThread(nullptr,0,PrefetchWorker,nullptr,0,nullptr)){CloseHandle(t);pfWorkers++;}
 }
}

static void PrefetchDrain(){
 std::vector<PrefetchJob*> done;
 AcquireSRWLockExclusive(&pfLock);done.swap(pfDone);ReleaseSRWLockExclusive(&pfLock);
 for(auto*j:done){
  pfLive.erase(j->key);
  if(j->jxlFailed)JxlFailed(j->key,"ahead");
  if(SUCCEEDED(j->hr)){
   if(j->toGpu&&j->gpuTex.Valid())GpuKeepArt(j->key,j->w,j->h,j->format,std::move(j->gpuTex),true);
   else if(!j->toGpu&&!j->pixels.empty())KeepAhead(j->key,j->w,j->h,j->format,j->pixels);
  }
  if(perf&&logFile)fprintf(logFile,"prefetch_done key=%08x ok=%d ms=%.1f hits=%llu unused=%llu taken=%llu waits=%llu\n",j->key,SUCCEEDED(j->hr),j->ms,pfHits,pfUnused,pfTaken,pfWaits);
  delete j;
 }
}

static void PrefetchClaim(uint32_t key){
 auto it=pfLive.find(key);if(it==pfLive.end())return;PrefetchJob*j=it->second;LONGLONG t=Now();bool waited=false;
 AcquireSRWLockExclusive(&pfLock);
 if(!j->started){pfQueue.erase(std::remove(pfQueue.begin(),pfQueue.end(),j),pfQueue.end());ReleaseSRWLockExclusive(&pfLock);pfLive.erase(it);delete j;pfTaken++;return;}
 while(!j->done){waited=true;SleepConditionVariableSRW(&pfFinished,&pfLock,INFINITE,0);}
 ReleaseSRWLockExclusive(&pfLock);pfWaits+=waited;
 PrefetchDrain();
 if(perf&&logFile&&waited)fprintf(logFile,"prefetch_wait key=%08x ms=%.1f\n",key,Ms(t));
}

static bool PrefetchEnqueueOne(uint32_t k,int w4,int h4,int format){
 if(pfLive.count(k)||missing.count(k))return false;
 if(gpuOn?gpuArtCache.count(k)!=0:decodedArt.count(k)!=0)return false;
 wchar_t path[MAX_PATH],jpath[MAX_PATH];
 swprintf_s(path,L"%s\\hires\\%08x.png",root,k);swprintf_s(jpath,L"%s\\hires-jxl\\%08x.jxl",root,k);
 bool png=false,jx=JxlCurrent(k,jpath,path,png,false);
 if(RkEDAsset(k)||RkDialogueCard(k)){
  swprintf_s(path,L"%s\\ko-cards\\%08x.png",root,k);
  jx=false;png=GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES;
 }
 if(!png&&!jx)return false;
 PrefetchEnsureWorkers();if(!pfWorkers)return false;
 auto*j=new PrefetchJob();
 j->key=k;j->w=w4;j->h=h4;j->format=format;j->pitch=((w4*(format?1:3))+3)&~3;
 j->jxl=jx;j->png=png;j->toGpu=gpuOn;
 wcscpy_s(j->path,path);wcscpy_s(j->jpath,jpath);
 pfLive[k]=j;
 AcquireSRWLockExclusive(&pfLock);pfQueue.push_back(j);ReleaseSRWLockExclusive(&pfLock);
 WakeConditionVariable(&pfWake);pfQueued++;
 return true;
}

static void PrefetchLoad(){
 pfTried=true;wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\prefetch.bin",root);FILE*f=nullptr;if(_wfopen_s(&f,path,L"rb")||!f)return;
 char magic[4]{};uint32_t n=0;if(fread(magic,1,4,f)==4&&!memcmp(magic,"RPF1",4)&&fread(&n,4,1,f)==1&&n<(1u<<20)){pfSeq.resize(n);if(fread(pfSeq.data(),sizeof(PfEntry),n,f)!=n)pfSeq.clear();}fclose(f);
 for(uint32_t i=0;i<pfSeq.size();i++)if(pfSeq[i].key){pfPos[pfSeq[i].key].push_back(i);pfDims[pfSeq[i].key]=(uint32_t(pfSeq[i].w)<<16)|uint32_t(pfSeq[i].h);}
 if(logFile){fprintf(logFile,"prefetch table=%zu pictures=%zu\n",pfSeq.size(),pfPos.size());}
}

// Pre-warm exact console & title 4K RGB textures loaded before Frame 1 (zero blocking!)
static void PrefetchStartupUI(){
 static bool done=false;if(done||!gpuOn||!hdPack||Off(OFF_AHEAD))return;done=true;
 static const uint32_t ui[]={
  0xe55d6be5u,0x70c9edabu,0x80c56882u,0x613371cdu,
  0x15f2be74u,0xfc85071fu,0x3cae7bedu,0xb1171d99u,0x93d20bcau,0x73d1571bu,0xc1e942c6u
 };
 for(uint32_t key:ui)PrefetchEnqueueOne(key,3200,2400,0);
}

static void PrefetchAfter(uint32_t key){
 if(Off(OFF_AHEAD)||flowWarmStage||!hdPack)return;   // 12-15: no 묶음, nothing to read ahead (RECON_TEST_NOPACK too)if(!pfTried)PrefetchLoad();
 auto it=pfPos.find(key);if(it==pfPos.end())return;
 const auto&at=it->second;int64_t p=-1;bool sure=false;
 for(auto q:at)if(int64_t(q)>pfCursor&&int64_t(q)<=pfCursor+96){p=q;sure=true;break;}
 if(p<0){p=at[0];sure=at.size()==1;for(auto q:at)if(std::llabs(int64_t(q)-pfCursor)<std::llabs(p-pfCursor))p=q;}
 pfCursor=p;if(!sure)return;
 int maxPerCall=gpuOn?6:2,maxAhead=gpuOn?20:3,window=gpuOn?24:12,queued=0;
 for(size_t q=size_t(p)+1;q<pfSeq.size()&&pfSeq[q].key&&queued<maxPerCall&&pfAhead+int(pfLive.size())<maxAhead&&q<=size_t(p)+size_t(window);q++){
  const PfEntry&e=pfSeq[q];if(e.key==key)continue;
  if(PrefetchEnqueueOne(e.key,e.w*4,e.h*4,0))queued++;
 }
}
