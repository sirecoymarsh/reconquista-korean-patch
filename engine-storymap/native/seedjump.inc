// ------------------------------------------------------------------------------------------------ 1.4 1단계 seedjump (설계_엔진현대화_1.4.md 5절·13절)
// 씨앗 = 예전 방식 감기(flowFast)가 노드 S 의 here 쓰기를 지나는 순간의 엔진 저장 이미지. <게임>\storymap-seeds\s<gid>.sav, 목록은 seeds.idx.
// 본편·기록 점프(다시보기 아님)는 길(뿌리→목표, 목표 포함)을 뒤에서부터 훑어 가장 깊은 씨앗을 고르고, FCLoop 결과 5 자리에서 start 다시 시작 대신
//  FCReplayReturn 과 같은 불러오기(결과 2)를 건 뒤 거기서부터 감는다. 끄기: RECON_OFF=seedjump. 묶음이 없거나 scenario.arc·storymap.bin 과 안 맞으면
//  seed_disabled reason=… 를 한 번 남기고 예전 방식(scheduler_restart).
// 불러온 뒤 첫 FCLoop(SeedResume): 0x5123d0 을 점프 준비 때 값으로(13.3). 기록 버퍼 40,000바이트를 떠 두고, 본문이 저장된 IP 에서 다시 도는 때
//  (이미지 맨 위 프레임의 대본, IP = pop 자리 + 12 의 첫 flowFast 읽기)에 되돌린다(13.2: 불러오기 사건 처리기가 그사이 \w 를 붙인다).
//  목표가 씨앗 자신이면 거기서 도착 처리(FCArrive). 아니면 flowFast·flowWarmStage=fcStartStage 로 감기를 잇는다.
// 짝 이미지(12-14): 엔진은 저장 지점(처리기 0x41e380)마다 저장 이미지를 뜨고, 불러오기(0x41de40)는 머리·프레임을 파일 것으로 둔 채 변수표 사본 수를 0 으로 둔다
//  (0x41e25c). 예전 방식이 목표에서 쥔 이미지는 마지막으로 지난 저장 지점 P 의 것이라, 씨앗 S 와 목표 사이에 저장 지점이 없으면 씨앗 길만 변수 없는 이미지를
//  쥐었다(다시보기 시작의 복귀 저장 majiro_9996.sav 가 42,120B·변수 0 → 복귀 뒤 다음 VM 초기화 0x41c098 에서 멈춤). 그래서 생성기는 S 에서 처리기를 부르기
//  직전의 이미지를 짝 p<gid>.sav 로 쓰고(같은 것이 이어지면 앞 짝을 가리킨다), 씨앗을 뜬 뒤 그 짝을 되놓는다. 점프는 불러온 뒤 첫 FCLoop 에서 짝을 놓는다
//  (SjImgApply = 처리기의 사본 늘리기 + 불러오기의 항목 되살리기 0x41d580, 정수·실수의 [+8] 은 파일 값).
// 글자 모양(12-14): 대본의 글자 명령 f(글꼴·크기·폭·줄 간격)·c(색)가 쓰는 0x495f20 묶음은 저장 이미지 밖이라 불러오기가 되놓지 않는다(점프 전 값이
//  남는다). 생성기가 S 의 here 쓰기 때 값을 색인에 넣고, 점프는 본문이 다시 도는 첫 flowFast 읽기(13.2 와 같은 때)에 되놓는다.
// 생성기: RECON_SEEDGEN=<폴더>. 후보 = 장마다 첫 쪽(kind 0) + RECON_SEEDGEN_STEP 쪽 간격 + RECON_SEEDGEN_LIST(파일, gid 한 줄에 하나).
//  RECON_SEEDGEN_ONLY=<파일> 이면 그 파일의 gid 만(다시 굽기·시험).
//  깊은 것부터 예전 방식(testNoStage2)으로 감으며 지나가는 후보를 모두 찍는다(씨앗은 쓰지 않는다). 끝나면 seeds.idx·seeds-diag.tsv 를 쓰고 seedgen done.
// 시험(RECON_PERF): op 200 = 지금 엔진이 쥔 저장 이미지를 RECON_EQ_DIR\eq_<order>.sav 로(0x41e9b0 만), 201/202 = 씨앗 쓰기 켬/끔, 203 = 상태.
//  WM_APP+87(wp=order) = 지도 없이 그 순번으로 본편 점프(지도 점프와 같은 FCPrepare·덮개·멈춤 깃발).
// 로그에는 수·해시·자산 이름만.
static void FCArrive(int id);static bool FCPrepare(int,bool,bool);
static const int SJ_STYLE=0x40;   // 글자 모양 기록 크기(SjStyleGet)
struct SjSeed {int gid;uint32_t size,crc;int img;uint32_t imgSize,imgCrc;unsigned char style[SJ_STYLE];};   // img = 짝 이미지 p<img>.sav, style = S 의 글자 모양
static std::unordered_map<int,SjSeed> sjSeeds;static int sjBundle=0;     // 0 = 아직 안 봄, 1 = 유효, -1 = 끔
static bool sjUse=true;static int sjGid=-1,sjPhase=0,sjD0=0;
// 불러오기 처리기(CONSOLE.MJO 프레임 2~4)는 감기(빠른 모드)로 돌린다. 목표 = 씨앗이면 본문이 돌아오는 첫 flowFast 읽기에서 도착(sjArrivePending).
// sjLoadReal: 처리기는 진짜 그리기(1단계)로, 본문이 돌아온 뒤 스텁(2단계)으로. 시험 op 204/205·206/207 로 켜고 끈다(RECON_PERF).
static bool sjDeferArrive=true,sjLoadReal=false,sjArrivePending=false;static int sjPendingStage=0;            // sjPhase 1 = 불러오기 걸림, 2 = 불러온 뒤 감는 중
static LONGLONG sjT0=0,sjTSched=0,sjTResume=0;static double sjLoadMs=-1,sjStubMs=-1;
static std::vector<unsigned char> sjImg;static int sjImgGid=-1;   // 고른 씨앗의 짝 이미지(점프 준비 때 읽어 둔다)
static unsigned char sjHist[40000];static bool sjHistArmed=false;static uint32_t sjHistScript=0;static int sjHistIp=-1,sjHistW=-1;
static const bool sgOn=GetEnvironmentVariableW(L"RECON_SEEDGEN",nullptr,0)>0;   // 생성기(아래)
// ---- CRC32(zlib 과 같은 값: 다항식 0xedb88320, 앞뒤 뒤집기). 8바이트씩
static uint32_t sjCrcT[8][256];
static void SjCrcInit(){static bool done=false;if(done)return;done=true;
 for(uint32_t i=0;i<256;i++){uint32_t c=i;for(int k=0;k<8;k++)c=(c&1)?0xedb88320u^(c>>1):c>>1;sjCrcT[0][i]=c;}
 for(int t=1;t<8;t++)for(int i=0;i<256;i++)sjCrcT[t][i]=(sjCrcT[t-1][i]>>8)^sjCrcT[0][sjCrcT[t-1][i]&255];}
static uint32_t SjCrc(uint32_t crc,const unsigned char*p,size_t n){SjCrcInit();crc=~crc;
 while(n&&(uintptr_t(p)&3)){crc=sjCrcT[0][(crc^*p++)&255]^(crc>>8);n--;}
 while(n>=8){uint32_t a,b;memcpy(&a,p,4);memcpy(&b,p+4,4);a^=crc;
  crc=sjCrcT[7][a&255]^sjCrcT[6][(a>>8)&255]^sjCrcT[5][(a>>16)&255]^sjCrcT[4][a>>24]^sjCrcT[3][b&255]^sjCrcT[2][(b>>8)&255]^sjCrcT[1][(b>>16)&255]^sjCrcT[0][b>>24];p+=8;n-=8;}
 while(n--)crc=sjCrcT[0][(crc^*p++)&255]^(crc>>8);return ~crc;}
static bool SjFileCrc(const wchar_t*path,uint32_t&size,uint32_t&crc){size=0;crc=0;HANDLE h=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);if(h==INVALID_HANDLE_VALUE)return false;
 LARGE_INTEGER sz{};if(!GetFileSizeEx(h,&sz)||sz.QuadPart>0x7fffffffLL){CloseHandle(h);return false;}size=uint32_t(sz.QuadPart);
 static std::vector<unsigned char> buf(1u<<20);bool ok=true;uint64_t got=0;for(;;){DWORD n=0;if(!ReadFile(h,buf.data(),DWORD(buf.size()),&n,nullptr)){ok=false;break;}if(!n)break;crc=SjCrc(crc,buf.data(),n);got+=n;}
 CloseHandle(h);return ok&&got==size;}
static uint32_t SjFnv(const char*p,size_t n){uint32_t h=2166136261u;for(size_t i=0;i<n&&p[i];i++){h^=(unsigned char)p[i];h*=16777619u;}return h;}
static void SjAscii(char*p){for(;*p;p++)if((unsigned char)*p<0x21||(unsigned char)*p>0x7e)*p='?';}
static int SjWCount(){const unsigned char*q=(const unsigned char*)0x4f3a80;int w=0;for(int k=0;k+4<40000;k++)if(q[k]==0x5c&&q[k+1]=='w'&&q[k+2]==0&&q[k+3]==5&&q[k+4]==0)w++;return w;}
static uint32_t SjHistHash(){uint32_t h=2166136261u;const unsigned char*p=(const unsigned char*)0x4f3a80;for(int i=0;i<40000;i++){h^=p[i];h*=16777619u;}return h;}   // 탐침의 hist= 와 같은 FNV-1a
// ---- 글자 모양: 0x495f20 글꼴 이름(32) · +0x20 넷째 값 · +0x24 깃발 · +0x28 크기 · +0x2c 폭 · +0x30 줄 간격 · +0x34/+0x38 색(f·c 처리기 0x414b5c·0x414d73)
//  + 0x495f84(바탕 글꼴과 같으면 1 = 글리프 캐시). 펜 자리(+0x48~)는 처리기가 쪽마다 다시 놓으므로 넣지 않는다
static void SjStyleGet(unsigned char*o){memcpy(o,(const void*)0x495f20,0x3c);memcpy(o+0x3c,(const void*)0x495f84,4);}
static bool SjStyleSame(const unsigned char*a,const unsigned char*b){return !strncmp((const char*)a,(const char*)b,32)&&!memcmp(a+0x20,b+0x20,SJ_STYLE-0x20);}
static void SjStyleText(const unsigned char*s,char*o,size_t n){char face[33];memcpy(face,s,32);face[32]=0;for(char*p=face;*p;p++){unsigned char c=(unsigned char)*p;*p=c==' '?'_':(c<0x21||c>0x7e)?'?':char(c);}
 const int*v=(const int*)(s+0x20);sprintf_s(o,n,"face=%s p4=%d flag=%d size=%d width=%d pitch=%d c=%08x,%08x cache=%d",face[0]?face:"-",v[0],v[1],v[2],v[3],v[4],unsigned(v[5]),unsigned(v[6]),*(const int*)(s+0x3c));}
// ---- 저장 이미지(엔진이 다음 저장에 쓰는 사본): 머리 0xa3e0 @0x4fd7c8(수 +0x9c..+0xa4, 기록 버퍼 +0x7a0), 프레임 @0x507ba8, 변수표 사본
//  [0x5123c4]/[0x5123c8]/[0x5123cc](칸 수 [0x4e9e00]/[0x4f3a7c]/[0x4f3a78], 처리기 0x41e458~0x41e4e1). 파일 = 머리 + 썸네일(없음) + 프레임 + 표 A·B·C(16B) + 묶음
static bool SjReadAll(const wchar_t*path,std::vector<unsigned char>&d){d.clear();FILE*f=nullptr;if(_wfopen_s(&f,path,L"rb")||!f)return false;
 fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);bool ok=n>0&&n<(1L<<24);if(ok){d.resize(size_t(n));ok=fread(d.data(),1,d.size(),f)==d.size();}fclose(f);if(!ok)d.clear();return ok;}
static uint32_t SjU(const std::vector<unsigned char>&d,size_t at){uint32_t v;memcpy(&v,d.data()+at,4);return v;}
static size_t SjImgTab(const std::vector<unsigned char>&d){return 0xa3e0+size_t(SjU(d,0x90)+1)*0xa8;}   // 표 A 의 자리
static bool SjImgCheck(const std::vector<unsigned char>&d,const char*&why){static const char magic[16]="MajiroSavV1.103";why="";
 if(d.size()<0xa3e0+0xa8||memcmp(d.data(),magic,16)){why="magic";return false;}
 uint32_t depth=SjU(d,0x90),na=SjU(d,0x9c),nb=SjU(d,0xa0),nc=SjU(d,0xa4),blob=SjU(d,0xa8);
 if(SjU(d,0x94)||SjU(d,0x98)){why="thumb";return false;}if(depth>63||na>65536||nb>65536||nc>65536){why="counts";return false;}
 if(SjImgTab(d)+size_t(na+nb+nc)*16+blob!=d.size()){why="size";return false;}
 const uint32_t*e=(const uint32_t*)(d.data()+SjImgTab(d));
 for(size_t i=0;i<size_t(na+nb+nc);i++){uint32_t t=e[i*4+1];if(t>5){why="type";return false;}if(t>=2&&size_t(e[i*4+2])+0x10>blob){why="blob_ref";return false;}}return true;}
static bool SjImgVolatile(const std::vector<unsigned char>&d,size_t i){size_t e0=SjImgTab(d),n=size_t(SjU(d,0x9c)+SjU(d,0xa0)+SjU(d,0xa4));   // 객체 항목의 힙 포인터 [+0xc]
 return i>=e0&&i<e0+n*16&&(i-e0)%16>=12&&SjU(d,e0+(i-e0)/16*16+4)>=2;}
static uint32_t SjImgKey(const std::vector<unsigned char>&d){uint32_t h=2166136261u;for(size_t i=0;i<d.size();i++){if(SjImgVolatile(d,i))continue;h^=d[i];h*=16777619u;}return h;}
static int SjImgDiff(const std::vector<unsigned char>&a,const std::vector<unsigned char>&b){if(a.size()!=b.size())return -2;int n=0;for(size_t i=0;i<a.size();i++)if(a[i]!=b[i]&&!SjImgVolatile(a,i))n++;return n;}
// 처리기 첫머리와 같이 지금 사본 항목을 놓고(0x41e7e0: 수 0), 머리·프레임을 파일 것으로, 표마다 칸을 늘린 뒤(처리기와 같은 수+0x100) 불러오기의 항목 되살리기
//  0x41d580(dst, src, 묶음, 범위 1·2·3)로 채운다. 정수·실수의 [+8] 은 파일 값 그대로(지역 표의 0 칸). 묶음은 값 복사본(0x41d580 이 새 객체 자리를 적는다)
static int sjImgHazard=0;   // 마지막 SjImgApply 에서 고치기 전 「배열 표시 0·원소 표시 -1」이던 원소 수(진단, seed_image hazard=)
// 낮은 주소(12-14): 0x41d580 의 「이미 불러온 객체」 가름은 (묶음 주소+자리) 와 자리를 부호 있는 수로 견준다(cmp·jge, 0x41d5d4 등). exe 가 LARGE_ADDRESS_AWARE 라
//  묶음이 2 GB 위에 잡히면 그 가름이 뒤집혀 묶음 객체의 [+4](자리 값)를 포인터로 읽는다. 엔진 불러오기(0x41de40)의 묶음도 같은 처지지만 짝 묶음은 이 DLL 이 잡으니
//  VirtualAlloc(아래부터 찾는다)으로 2 GB 아래에 두고, 그래도 위면 엔진 상태를 건드리기 전에 그만둔다(why=high_addr).
static bool SjImgApply(const std::vector<unsigned char>&d,const char*&why){if(!SjImgCheck(d,why))return false;
 uint32_t depth=SjU(d,0x90),cnt[3]={SjU(d,0x9c),SjU(d,0xa0),SjU(d,0xa4)};
 size_t bo=SjImgTab(d)+size_t(cnt[0]+cnt[1]+cnt[2])*16,bn=d.size()-bo;
 unsigned char*blob=(unsigned char*)VirtualAlloc(nullptr,bn?bn:1,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
 if(!blob||uintptr_t(blob)+bn>=0x80000000u){if(blob)VirtualFree(blob,0,MEM_RELEASE);why="high_addr";return false;}
 if(bn)memcpy(blob,d.data()+bo,bn);   // 값 복사본(0x41d580 이 새 객체 자리를 묶음에 적는다)
 ((void(__cdecl*)())0x41e7e0)();
 memcpy((void*)0x4fd7c8,d.data(),0xa3e0);memcpy((void*)0x507ba8,d.data()+0xa3e0,size_t(depth+1)*0xa8);
 const uint32_t*src=(const uint32_t*)(d.data()+SjImgTab(d));
 static const uintptr_t arrAt[3]={0x5123c4,0x5123c8,0x5123cc},capAt[3]={0x4e9e00,0x4f3a7c,0x4f3a78};
 for(int t=0;t<3;t++){int&cap=*(int*)capAt[t];uintptr_t&arr=*(uintptr_t*)arrAt[t];
  if(int(cnt[t])>=cap){cap=int(cnt[t])+0x100;arr=(uintptr_t)((void*(__cdecl*)(void*,int))0x43b5f0)((void*)arr,cap*16);}
  for(uint32_t i=0;i<cnt[t];i++,src+=4){uint32_t*dst=(uint32_t*)arr+size_t(i)*4;((void(__cdecl*)(void*,const void*,void*,int))0x41d580)(dst,src,blob,t+1);if(src[1]<=1)dst[2]=src[2];}}
 // 표시 칸 고르기(12-14): 0x41d580 은 새 객체의 [+4](저장기 0x41e9b0 의 표시)를 쓰지 않는다(힙 찌꺼기). 저장기 첫 바퀴(0x41dbf0, 표시 0)는 표시가 이미 0 인
 //  문자열 배열(형 5)의 원소를 건너뛰므로, 배열 0·원소 -1 이 겹치면 크기 바퀴(표시 -1)가 그 원소를 빼고 쓰기 바퀴(0x41dcb0)는 쓴다 → 머리 +0xa8(묶음 크기)
 //  < 실제 묶음. 그 세이브를 불러오면(0x41de40 은 머리 크기만큼 읽는다) 끝 객체를 넘쳐 읽는다(final4 B_44020: 2621 < 2634, 끝 지역 문자열).
 //  처리기(0x41da40)가 지은 이미지는 배열 사본 표시 = 제 주소(0 아님)라 안 생긴다. 만든 객체의 표시를 모두 0 으로 — 크기 바퀴가 객체마다 한 번씩 센다.
 sjImgHazard=0;
 for(int t=0;t<3;t++){uint32_t*arr=*(uint32_t**)arrAt[t];if(!arr)continue;
  for(uint32_t i=0;i<cnt[t];i++){uint32_t*e=arr+size_t(i)*4;uint32_t ty=e[1];if(ty<2||ty>5)continue;uint32_t*o=(uint32_t*)(uintptr_t)e[3];if(!o)continue;
   if(ty==5){uint32_t m=o[2]*o[3]*o[4];for(uint32_t j=0;j<m;j++){uint32_t*el=(uint32_t*)(uintptr_t)o[5+j];if(!el)continue;if(o[1]==0&&el[1]==0xffffffffu)sjImgHazard++;el[1]=0;}}
   o[1]=0;}}
 VirtualFree(blob,0,MEM_RELEASE);
 return true;}
// 처리기 첫 줄(0x41e7c0)처럼 산 표(이름 있는 변수·바닥 문맥의 문맥·지역)의 배열 객체 사본 자리 [+4] 를 비운다 — 생성기가 S 에서 뜬 사본을 놓은 뒤 남는 가리킴 정리
static void SjLiveClearCopy(){uintptr_t ctx=0;for(uintptr_t c=*(uintptr_t*)0x5123b8;c;c=*(uintptr_t*)(c+0x1c))if(!*(int*)(c+4)){ctx=c;break;}
 auto clr=[](uintptr_t arr,int n){if(!arr)return;for(int i=0;i<n;i++)((void(__cdecl*)(void*))0x41e7c0)((void*)(arr+size_t(i)*16));};
 clr(*(uintptr_t*)0x5123b4,*(int*)0x5123a8);if(ctx){int depth=*(int*)ctx;clr(*(uintptr_t*)(ctx+0x20),*(int*)(ctx+8));clr(*(uintptr_t*)(ctx+0x24),*(int*)(ctx+depth*0x4c+0x30));}}
// 소리 채널 여섯(BGM, 효과음 l1~l4, 음성 v)의 울림·이름과 반복 깃발 넷(0x569630~3c) — 01_판정.md 「기록만」
static int SjStat(int h){return h?((int(__cdecl*)(int))0x447bd0)(h):0;}
static void SjSound(char*out,size_t n){
 struct C{int h;const char*name;}c[5]={{*(int*)0x569620,(const char*)0x569640},{*(int*)0x56961c,(const char*)0x56994c},{*(int*)0x569624,(const char*)0x569a50},{*(int*)0x569628,(const char*)0x569b54},{*(int*)0x56962c,(const char*)0x569c58}};
 static const char*tag[5]={"bgm","l1","l2","l3","l4"};size_t at=0;out[0]=0;
 for(int i=0;i<5;i++){int st=SjStat(c[i].h);char nm[80]{};if(st){strncpy_s(nm,c[i].name,_TRUNCATE);SjAscii(nm);}
  int k=sprintf_s(out+at,n-at,"%s%s=%s:%d",i?" ":"",tag[i],st&&nm[0]?nm:"-",st);if(k>0)at+=k;}
 sprintf_s(out+at,n-at," v=%d loop=%d%d%d%d",SjStat(*(int*)0x569618),*(int*)0x569630!=0,*(int*)0x569634!=0,*(int*)0x569638!=0,*(int*)0x56963c!=0);}
// ---- 묶음(seeds.idx): "RKSD0003", scenario.arc 크기·CRC32, storymap.bin 크기·CRC32, 수, (gid, 크기, CRC32, 짝 gid, 짝 크기, 짝 CRC32, 글자 모양 64바이트)×수,
//  "RKSDEND!" — 수는 모두 4바이트 little-endian. 옛 "RKSD0001"(짝 없음)·"RKSD0002"(글자 모양 없음)는 받지 않는다(reason=old_index → 예전 방식)
static void SjSeedPathW(wchar_t*o,size_t n,int gid){swprintf_s(o,n,L"%s\\storymap-seeds\\s%d.sav",root,gid);}
static void SjDisable(const char*why){sjBundle=-1;sjSeeds.clear();char b[200];sprintf_s(b,"seed_disabled reason=%s",why);FCLog(b);}
static bool SjBundle(){if(sjBundle)return sjBundle>0;
 if(Off(OFF_SEEDJUMP)){SjDisable("off");return false;}if(sgOn){SjDisable("seedgen");return false;}
 auto t=Now();wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\storymap-seeds\\seeds.idx",root);FILE*f=nullptr;if(_wfopen_s(&f,p,L"rb")||!f){SjDisable("no_bundle");return false;}
 std::vector<unsigned char>d;fseek(f,0,SEEK_END);long len=ftell(f);fseek(f,0,SEEK_SET);if(len<36||len>(1L<<24)){fclose(f);SjDisable("bad_index");return false;}
 d.resize(size_t(len));bool rd=fread(d.data(),1,d.size(),f)==d.size();fclose(f);if(!rd){SjDisable("bad_index");return false;}
 auto u=[&](size_t at){uint32_t v;memcpy(&v,d.data()+at,4);return v;};
 uint32_t ss=u(8),sc=u(12),ms=u(16),mc=u(20),count=u(24);
 if(!memcmp(d.data(),"RKSD0001",8)||!memcmp(d.data(),"RKSD0002",8)){SjDisable("old_index");return false;}const size_t E=24+SJ_STYLE;
 if(memcmp(d.data(),"RKSD0003",8)||count>200000||d.size()!=28+size_t(count)*E+8||memcmp(d.data()+d.size()-8,"RKSDEND!",8)){SjDisable("bad_index");return false;}
 uint32_t s2=0,c2=0;char w[160];swprintf_s(p,L"%s\\scenario.arc",root);
 if(!SjFileCrc(p,s2,c2)||s2!=ss||c2!=sc){sprintf_s(w,"scenario_mismatch size=%u crc=%08x bundle=%u/%08x",s2,c2,ss,sc);SjDisable(w);return false;}
 swprintf_s(p,L"%s\\storymap.bin",root);
 if(!SjFileCrc(p,s2,c2)||s2!=ms||c2!=mc){sprintf_s(w,"storymap_mismatch size=%u crc=%08x bundle=%u/%08x",s2,c2,ms,mc);SjDisable(w);return false;}
 for(uint32_t i=0;i<count;i++){size_t at=28+size_t(i)*E;int g=int(u(at));SjSeed e{g,u(at+4),u(at+8),int(u(at+12)),u(at+16),u(at+20)};memcpy(e.style,d.data()+at+24,SJ_STYLE);sjSeeds[g]=e;}
 sjBundle=1;char b[120];sprintf_s(b,"seed_bundle ok seeds=%u ms=%.1f",count,Ms(t));FCLog(b);return true;}
static bool SjSeedOk(const SjSeed&s){wchar_t p[MAX_PATH];SjSeedPathW(p,MAX_PATH,s.gid);uint32_t sz,cr;return SjFileCrc(p,sz,cr)&&sz==s.size&&cr==s.crc;}
static bool SjImgLoadFor(const SjSeed&s){wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\storymap-seeds\\p%d.sav",root,s.img);const char*why="";   // 짝 이미지를 읽어 둔다(크기·CRC·생김새)
 if(!SjReadAll(p,sjImg)||sjImg.size()!=s.imgSize||SjCrc(0,sjImg.data(),sjImg.size())!=s.imgCrc||!SjImgCheck(sjImg,why)){sjImg.clear();return false;}sjImgGid=s.img;return true;}
static bool SeedsReady(){return sjUse&&SjBundle();}   // FCAskMain 의 문구
// ---- 점프 준비(FCPrepare): 다시보기가 아니면 길을 뒤에서부터 훑어 가장 깊은 씨앗. 있으면 startIdx 를 그 자리로
static void FfReset();
static void SeedPick(bool replay,const std::vector<int>&path,size_t&startIdx){sjGid=-1;sjImgGid=-1;sjImg.clear();sjPhase=0;sjHistArmed=false;sjArrivePending=false;sjPendingStage=0;sjT0=Now();sjTSched=0;sjLoadMs=-1;sjStubMs=-1;sjD0=*(int*)0x5123d0;FfReset();
 if(replay||!sjUse||!SjBundle())return;
 for(size_t i=path.size();i-->0;){auto it=sjSeeds.find(path[i]);if(it==sjSeeds.end())continue;
  if(!SjSeedOk(it->second)){char b[96];sprintf_s(b,"seed_skip gid=%d reason=file",path[i]);FCLog(b);continue;}
  if(!SjImgLoadFor(it->second)){char b[96];sprintf_s(b,"seed_skip gid=%d reason=image img=%d",path[i],it->second.img);FCLog(b);continue;}
  sjGid=path[i];startIdx=i;return;}}
// ---- FCLoop 결과 5 자리: 씨앗이 골라져 있으면 FCReplayReturn 과 같은 불러오기(경로·깃발 다섯·0x5123d8 목록 비우기·0x43ed20)를 걸고 2
static bool SeedSchedule(){if(sjGid<0)return false;char p[64];sprintf_s(p,"storymap-seeds\\s%d.sav",sjGid);   // 게임 폴더 기준(FC_RETURN 처럼)
 strcpy_s((char*)0x4fd6c0,260,p);*(int*)0x5123d0=1;*(int*)0x5123dc=1;*(int*)0x5123e0=1;*(int*)0x4f3a68=0;*(int*)0x4f3a60=0;
 for(uintptr_t q=*(uintptr_t*)0x5123d8;q;){uintptr_t next=*(uintptr_t*)(q+0x30);((void(__cdecl*)(void*))0x449ceb)((void*)q);q=next;}*(uintptr_t*)0x5123d8=0;((void(__cdecl*)())0x43ed20)();
 *(int*)0x494888=2;sjPhase=1;sjTSched=Now();char b[120];sprintf_s(b,"scheduler_seed order=%d seed_gid=%d stage=%d",fcPending+1,sjGid,fcStartStage);FCLog(b);return true;}
// 변수 표: 이름 있는 변수(@, 수 [0x5123a8], 배열 [0x5123b4]) · 바닥 문맥의 문맥 변수(%, [ctx+8] 수, [ctx+0x20] 배열, ctx=[0x56e1a8]).
//  항목 16바이트 {해시, 형, 범위, 값}(엔진 0x41d580: [+8]=범위, 정수·실수는 [+0xc] 가 값, 형 2~5 는 [+0xc] 가 참조 수 달린 객체).
//  불러오기 사건 처리기(pic.mjo 등)는 예전 방식에 없는 일을 한다: 변수를 뒤에 붙이고(%2414d973·%58e065cb, @c2c36db6) 있던 정수 값을 바꾼다
//  (불러오기 전환 pic.mjo 9db1da35 의 인자 @715a73c0 -1→-119, @9191a4ac 0→1000, 손잡이 @1635363c·@9c805929 …).
//  본문이 다시 돌 때: 뒤에 붙은 것은 모두 정수·실수일 때만 수를 불러온 직후로 줄인다. 바뀐 값은 sjDead 의 것만 되돌린다 —
//  9db1da35 첫머리에서 먼저 쓰고 그 함수 안에서만 읽는(또는 아무도 읽지 않는) 변수라 옛 값이 다시 읽히는 일이 없다(죽은 값. scenario 24787a70 를
//  대본 분석으로 확인, 다른 scenario 면 묶음이 거부된다). 나머지(엔진 손잡이 = 이 과정에서 새로 만든 객체, 산 상태)는 되돌리면 안 되므로 그대로 두고 적는다(kept=).
//  @92cec038(12-14 씨앗 전수 263 에서 찾음): yazlib.mjo 의 HOT_RESET 뒤 처리기 53287f36 이 비를 인자 하나로 다시 켜면 $rain_play@KOEKOE 첫머리가
//  _fast(인자 없으면 0)를 베껴 쓴다. 대본 어디서도 읽지 않는다(쓰는 곳 하나뿐). 장면은 늘 ('ame',1) 로 켜므로 예전 방식은 1, 불러오기는 0 이 된다.
static const uint32_t sjDead[]={0x715a73c0,0x9191a4ac,0x42e40acb,0x4469db23,0x39aed6bc,0x92cec038};
static bool SjIsDead(uint32_t h){for(uint32_t d:sjDead)if(d==h)return true;return false;}
struct SjTab {int n=-1;std::vector<uint32_t> e;};static SjTab sjTabA,sjTabT;static uintptr_t sjCtx=0;
static void SjTabSnap(SjTab&t,const int*count,uintptr_t arr){t.n=count?*count:-1;t.e.clear();if(t.n<=0||t.n>65536||!arr)return;t.e.assign((const uint32_t*)arr,(const uint32_t*)arr+size_t(t.n)*4);}
static void SjTabTrim(const char*name,SjTab&t,int*count,uintptr_t arr,bool dead){if(!count||t.n<0)return;int n=*count;char b[600];
 int fixed=0,kept=0,obj=0,kf=0,kk=0,ko=0;char fx[200]{},kp[200]{},ob[120]{};
 for(int i=0;i<std::min(n,t.n)&&!t.e.empty();i++){uint32_t*x=(uint32_t*)arr+i*4;const uint32_t*y=t.e.data()+i*4;
  if(x[0]!=y[0]||x[1]!=y[1]){if(obj++<6&&ko<100)ko+=sprintf_s(ob+ko,sizeof ob-ko,"%s%08x:kind",ko?",":"",x[0]);continue;}
  if(x[3]==y[3])continue;
  if(x[1]<=1&&dead&&SjIsDead(x[0])){if(kf<160)kf+=sprintf_s(fx+kf,sizeof fx-kf,"%s%08x:%d>%d",kf?",":"",x[0],int(x[3]),int(y[3]));x[3]=y[3];fixed++;}
  else if(x[1]<=1){if(kk<160)kk+=sprintf_s(kp+kk,sizeof kp-kk,"%s%08x",kk?",":"",x[0]);kept++;}
  else if(obj++<6&&ko<100)ko+=sprintf_s(ob+ko,sizeof ob-ko,"%s%08x:t%u",ko?",":"",x[0],x[1]);}
 int k=sprintf_s(b,"seed_vars table=%s loaded=%d now=%d restored=%d [%s] kept=%d [%s] obj=%d [%s]",name,t.n,n,fixed,fx,kept,kp,obj,ob);
 if(n>t.n){bool ints=true;k+=sprintf_s(b+k,sizeof b-k," extra=");
  for(int i=t.n;i<n;i++){const uint32_t*x=(const uint32_t*)arr+i*4;if(x[1]>1)ints=false;if(k<540)k+=sprintf_s(b+k,sizeof b-k,"%s%08x:t%u",i>t.n?",":"",x[0],x[1]);}
  if(ints)*count=t.n;k+=sprintf_s(b+k,sizeof b-k," %s",ints?"trimmed":"kept_non_int");}
 else if(n<t.n)k+=sprintf_s(b+k,sizeof b-k," shrunk");
 FCLog(b);}
// ---- 불러온 뒤 첫 FCLoop
static void SeedResume(){if(sjPhase!=1)return;sjPhase=2;sjTResume=Now();sjLoadMs=1000.0*(sjTResume-sjTSched)/freq.QuadPart;
 *(int*)0x5123d0=sjD0;                                                                 // 13.3
 memcpy(sjHist,(const void*)0x4f3a80,sizeof sjHist);sjHistW=SjWCount();               // 13.2 1안: 이미지 그대로인 버퍼
 sjCtx=*(uintptr_t*)0x56e1a8;SjTabSnap(sjTabA,(const int*)0x5123a8,*(uintptr_t*)0x5123b4);if(sjCtx)SjTabSnap(sjTabT,(const int*)(sjCtx+8),*(uintptr_t*)(sjCtx+0x20));else sjTabT.n=-1;
 int depth=*(int*)0x4fd858;sjHistScript=SjFnv((const char*)(0x507ba8+depth*0xa8),128);sjHistIp=*(int*)(0x507c28+depth*0xa8)+12;sjHistArmed=true;   // pop(2) + ld flowFast(10)
 fcVars[1].value=sjGid;fcStoryTick=GetTickCount64();                                   // here: 예전 방식은 S 의 here 쓰기 뒤 S 를 쥔다
 char b[200];sprintf_s(b,"seed_loaded order=%d seed_gid=%d load_ms=%.1f d0=%d stage=%d resume=%08x:%d depth=%d w=%d",fcPending+1,sjGid,sjLoadMs,sjD0,fcStartStage,sjHistScript,sjHistIp-12,depth,sjHistW);FCLog(b);
 auto ti=Now();const char*why="none";bool img=!sjImg.empty()&&SjImgApply(sjImg,why);   // 짝 이미지(예전 방식이 여기서 쥐는 저장 이미지). 씨앗 머리의 프레임을 위에서 읽은 뒤
 sprintf_s(b,"seed_image order=%d seed_gid=%d img=%d ok=%d%s%s n=%d/%d/%d depth=%d hazard=%d ms=%.2f",fcPending+1,sjGid,sjImgGid,int(img),img?"":" why=",img?"":why,*(int*)0x4fd864,*(int*)0x4fd868,*(int*)0x4fd86c,*(int*)0x4fd858,img?sjImgHazard:0,Ms(ti));FCLog(b);
 if(sjGid==fcTarget&&!sjDeferArrive){FCArrive(sjGid);return;}
 if(sjGid==fcTarget){sjArrivePending=true;flowFast.value=flowWarmStage=1;fcStoryEntered=false;*(int*)0x494894=1;return;}   // 처리기의 전환·대기를 빠른 모드로
 int st=sjLoadReal?1:fcStartStage;sjPendingStage=sjLoadReal&&fcStartStage==2?2:0;
 flowFast.value=flowWarmStage=st;fcStoryEntered=st==2;*(int*)0x494894=1;}   // 예전 방식이 S 의 here 뒤에 쥔 값
// 글자 모양을 S 의 것으로(본문이 다시 도는 때 = 불러오기 처리기가 다 돈 뒤). was = 불러온 뒤 남아 있던 값(점프 전 것)
static void SjStyleRestore(){auto it=sjSeeds.find(sjGid);if(it==sjSeeds.end())return;unsigned char now[SJ_STYLE];SjStyleGet(now);bool same=SjStyleSame(now,it->second.style);
 memcpy((void*)0x495f20,it->second.style,0x3c);memcpy((void*)0x495f84,it->second.style+0x3c,4);char s[200],w[200],b[460];SjStyleText(it->second.style,s,sizeof s);SjStyleText(now,w,sizeof w);
 sprintf_s(b,"seed_style seed_gid=%d changed=%d %s was_%s",sjGid,int(!same),s,w);FCLog(b);}
// VarFind 의 flowFast 읽기마다: 되돌릴 때를 기다리는 중이면 지금 문맥의 대본·IP 를 본다
static void SeedFlowRead(){if(!sjHistArmed)return;uintptr_t task=*(uintptr_t*)0x56e1a4;if(!task)return;uintptr_t ipAbs=*(uintptr_t*)task;if(!ipAbs)return;
 uintptr_t sc=((uintptr_t(__cdecl*)(uintptr_t))0x40a640)(ipAbs);if(!sc||int(ipAbs-*(uintptr_t*)(sc+0xa4))!=sjHistIp||SjFnv((const char*)sc,128)!=sjHistScript)return;
 int w=SjWCount();memcpy((void*)0x4f3a80,sjHist,sizeof sjHist);sjHistArmed=false;char b[120];sprintf_s(b,"seed_hist_restored w_loaded=%d w_before=%d",sjHistW,w);FCLog(b);SjStyleRestore();
 SjTabTrim("A",sjTabA,(int*)0x5123a8,*(uintptr_t*)0x5123b4,true);uintptr_t ctx=*(uintptr_t*)0x56e1a8;if(ctx&&ctx==sjCtx)SjTabTrim("T",sjTabT,(int*)(ctx+8),*(uintptr_t*)(ctx+0x20),false);
 else if(ctx!=sjCtx){sprintf_s(b,"seed_vars table=T context_changed");FCLog(b);}
 if(sjArrivePending){sjArrivePending=false;FCArrive(sjGid);}                                  // 목표 = 씨앗: 예전 방식이 here 쓰기 뒤 첫 flowFast 읽기에서 0 을 읽는 것과 같게
 else if(sjPendingStage){flowFast.value=flowWarmStage=sjPendingStage;fcStoryEntered=true;sjPendingStage=0;}}
// ---- 감기 중 here 사이 시간(가장 긴 다섯) — 시간 목표를 못 맞출 때 어디서 시간이 가는지(5.6)
//  RECON_PERF 에 RECON_FFTRACE 가 더해지면 here 마다 (gid, 점프 시작부터 ms)를 모아 도착 때 ff_trace 로 적는다(씨앗 간격 정하기용, 시험 전용).
static LONGLONG ffLast=0,ffT0=0;static int ffHeres=0,ffPrev=-1,ffFrom[5],ffTo[5];static double ffMs[5],ffFirst=-1;
static const bool ffTraceOn=GetEnvironmentVariableW(L"RECON_FFTRACE",nullptr,0)>0;static std::vector<std::pair<int,float>> ffTrace;
static void FfReset(){ffLast=ffT0=Now();ffHeres=0;ffPrev=-1;ffFirst=-1;ffTrace.clear();for(int i=0;i<5;i++){ffFrom[i]=ffTo[i]=-1;ffMs[i]=0;}}
static void FfHere(int id){if(!fcLoading)return;LONGLONG t=Now();double dt=1000.0*(t-ffLast)/freq.QuadPart;ffLast=t;int prev=ffPrev;ffPrev=id;
 if(ffTraceOn&&perf&&ffTrace.size()<200000)ffTrace.emplace_back(id,float(1000.0*(t-ffT0)/freq.QuadPart));if(ffHeres++==0){ffFirst=dt;return;}
 for(int i=0;i<5;i++)if(dt>ffMs[i]){for(int j=4;j>i;j--){ffMs[j]=ffMs[j-1];ffFrom[j]=ffFrom[j-1];ffTo[j]=ffTo[j-1];}ffMs[i]=dt;ffFrom[i]=prev;ffTo[i]=id;break;}}
// ---- 생성기
struct SgRec {int status=0;uint32_t size=0,crc=0;int img=-1;uint32_t imgSize=0,imgCrc=0;int rt=-1;std::string why,sound;unsigned char style[SJ_STYLE]{};};   // status 1 = 찍음, -1 = 못 찍음. img = 짝 이미지의 gid
static std::wstring sgDir;static std::vector<int> sgCand;static std::unordered_map<int,int> sgDepth;static std::unordered_map<int,SgRec> sgRec;
static int sgTarget=-1,sgJumps=0,sgStep=0,sgList=0;static bool sgBusy=false,sgDone=false,sgStarted=false;static ULONGLONG sgJumpTick=0,sgArriveTick=0;static LONGLONG sgT0=0;
static uint32_t sgScSize=0,sgScCrc=0,sgMapSize=0,sgMapCrc=0;static const UINT_PTR SG_TIMER=0x7e70;
static int sgImgLast=-1;static std::vector<int> sgImgOwn;static uint32_t sgImgLastKey=0,sgImgLastSize=0,sgImgLastCrc=0;static std::wstring sgRtDir;static bool sgAbort=false;   // 짝 이미지(같은 것이 이어지면 앞 것)
static void SgFail(int gid,const char*why){SgRec r;r.status=-1;r.why=why;sgRec[gid]=r;int n=gid>=0&&gid<int(fcGidNode.size())?fcGidNode[gid]:-1;
 char b[200];sprintf_s(b,"seedgen missing gid=%d order=%d reason=%s",gid,n>=0?fcNodes[n].order:-1,why);FCLog(b);}
static std::string SgSound(){char s[700];const char*img=(const char*)0x4fd7c8;char nm[5][80]{};const int at[5]={0xac,0x2ac,0x3ac,0x4ac,0x5ac};
 for(int i=0;i<5;i++){strncpy_s(nm[i],img+at[i],_TRUNCATE);SjAscii(nm[i]);if(!nm[i][0])strcpy_s(nm[i],"-");}
 sprintf_s(s,"bgm=%s loop=%d%d%d%d img_l1=%s img_l2=%s img_l3=%s img_l4=%s",nm[0],*(int*)0x569630!=0,*(int*)0x569634!=0,*(int*)0x569638!=0,*(int*)0x56963c!=0,nm[1],nm[2],nm[3],nm[4]);return s;}
// FCVar 의 FV_HERE 쓰기(감기 중, 도착 처리보다 앞): 후보면 찍는다(설계 5.2 1안 — 탐침 P1·P2 로 확인한 차례 그대로)
static void SgCapture(int gid){auto t=Now();unsigned char sty[SJ_STYLE];SjStyleGet(sty);int on=*(int*)0x5123e0,can=*(int*)0x5123dc;if(!on||!can){char w[64];sprintf_s(w,"save_point_off_on%d_can%d",on,can);SgFail(gid,w);return;}
 int*task=*(int**)0x56e1a4;if(!task){SgFail(gid,"no_task");return;}int sp=task[2];uintptr_t ipAbs=*(uintptr_t*)task;
 uintptr_t sc=((uintptr_t(__cdecl*)(uintptr_t))0x40a640)(ipAbs);int ipTask=sc?int(ipAbs-*(uintptr_t*)(sc+0xa4)):-1;
 int d0=*(int*)0x5123d0;auto save=[&](const wchar_t*wp){char ap[MAX_PATH*2];WideCharToMultiByte(CP_ACP,0,wp,-1,ap,sizeof ap,nullptr,nullptr);DeleteFileW(wp);
  *(int*)0x5123d0=0;((void(__cdecl*)(const char*))0x41e9b0)(ap);*(int*)0x5123d0=d0;};                      // FCSaveReturn 과 같은 앞뒤
 // 짝 이미지: 처리기를 부르기 전 엔진이 쥔 이미지 = 예전 방식이 이 자리에서 쥐는 것(앞 후보에서 뜬 사본은 그때 되놓았다)
 wchar_t pp[MAX_PATH];swprintf_s(pp,L"%s\\p%d.sav",sgDir.c_str(),gid);save(pp);std::vector<unsigned char>img;const char*why="";
 if(!SjReadAll(pp,img)||!SjImgCheck(img,why)){char w[64];sprintf_s(w,"image_%s",*why?why:"write");DeleteFileW(pp);SgFail(gid,w);return;}
 SgRec r;memcpy(r.style,sty,SJ_STYLE);uint32_t key=SjImgKey(img);bool fresh=!(sgImgLast>=0&&key==sgImgLastKey);
 if(!fresh){DeleteFileW(pp);r.img=sgImgLast;r.imgSize=sgImgLastSize;r.imgCrc=sgImgLastCrc;}
 else{r.img=gid;r.imgSize=uint32_t(img.size());r.imgCrc=SjCrc(0,img.data(),img.size());sgImgLast=gid;sgImgLastKey=key;sgImgLastSize=r.imgSize;sgImgLastCrc=r.imgCrc;sgImgOwn.push_back(gid);}
 ((void(__cdecl*)(int,int))0x41e380)(0,0);                                            // 저장 지점 처리기: 씨앗 이미지를 뜬다
 int*task2=*(int**)0x56e1a4;task2[2]=sp;                                              // 처리기가 올린 결과 하나를 내린다
 int depth=*(int*)0x4fd858;int&ip=*(int*)(0x507c28+depth*0xa8);ip+=8;                 // 처리기가 줄인 8 을 도로(불러오면 here 쓰기 바로 뒤부터)
 bool frame=task2==task&&ip==ipTask;char fw[96]{};if(!frame)sprintf_s(fw,"frame_mismatch_task%d_ip%d_%d",int(task2==task),ip,ipTask);
 wchar_t wp[MAX_PATH];swprintf_s(wp,L"%s\\s%d.sav",sgDir.c_str(),gid);if(frame)save(wp);std::string snd=SgSound();   // 소리 칸은 씨앗 머리에서
 bool back=SjImgApply(img,why);if(back)SjLiveClearCopy();                              // 짝을 되놓는다(다음 후보의 짝이 예전 방식 것이 되도록)
 if(!back){SgFail(gid,"image_restore");sgAbort=true;return;}
 if(!sgRtDir.empty()){wchar_t rp[MAX_PATH];swprintf_s(rp,L"%s\\rt%d.sav",sgRtDir.c_str(),gid);save(rp);std::vector<unsigned char>b2;r.rt=SjReadAll(rp,b2)?SjImgDiff(img,b2):-3;}
 if(!frame){SgFail(gid,fw);return;}
 if(!SjFileCrc(wp,r.size,r.crc)||!r.size){SgFail(gid,"write");return;}r.status=1;r.sound=snd;sgRec[gid]=r;
 int n=fcGidNode[gid];char b[400];sprintf_s(b,"seedgen capture gid=%d order=%d chapter=%d bytes=%u crc=%08x depth=%d img=%d%s img_bytes=%u img_n=%u/%u/%u rt=%d ms=%.1f %s",gid,fcNodes[n].order,fcNodes[n].chapter,r.size,r.crc,depth,
  r.img,fresh?"(new)":"",r.imgSize,SjU(img,0x9c),SjU(img,0xa0),SjU(img,0xa4),r.rt,Ms(t),r.sound.c_str());FCLog(b);}
static void SgHere(int id){if(!sgOn||!flowFast.value||!sgStarted)return;if(!sgDepth.count(id)||sgRec.count(id))return;SgCapture(id);}
static void SgStart(){sgStarted=true;sgT0=Now();wchar_t v[MAX_PATH]{};GetEnvironmentVariableW(L"RECON_SEEDGEN",v,MAX_PATH);sgDir=v;CreateDirectoryW(v,nullptr);
 if(GetEnvironmentVariableW(L"RECON_SEEDGEN_RT",v,MAX_PATH)>0){sgRtDir=v;CreateDirectoryW(v,nullptr);}   // 시험: 되놓은 이미지를 다시 써서 짝과 견준다(묶음 밖 폴더)
 wchar_t s[32]{};if(GetEnvironmentVariableW(L"RECON_SEEDGEN_STEP",s,32)>0)sgStep=_wtoi(s);
 std::vector<int>want;wchar_t lp[MAX_PATH]{};bool only=GetEnvironmentVariableW(L"RECON_SEEDGEN_ONLY",lp,MAX_PATH)>0;   // ONLY: 그 파일의 gid 만(다시 굽기·시험)
 if(!only){for(auto&ch:fcChapters){int k=0;for(int i:ch.nodes){if(fcNodes[i].kind!=0)continue;if(k==0||(sgStep>0&&k%sgStep==0))want.push_back(fcNodes[i].gid);k++;}}}
 if(only||GetEnvironmentVariableW(L"RECON_SEEDGEN_LIST",lp,MAX_PATH)>0){FILE*f=nullptr;if(!_wfopen_s(&f,lp,L"r")&&f){int g;while(fscanf_s(f,"%d",&g)==1)if(g>=0&&g<int(fcGidNode.size())&&fcGidNode[g]>=0){want.push_back(g);sgList++;}fclose(f);}}
 std::sort(want.begin(),want.end());want.erase(std::unique(want.begin(),want.end()),want.end());
 for(int g:want){int d=0;for(int p=g;p>=0&&d<=int(fcCode.size());p=fcCode[p].parent)d++;sgDepth[g]=d;sgCand.push_back(g);}
 std::stable_sort(sgCand.begin(),sgCand.end(),[](int a,int b){return sgDepth[a]>sgDepth[b];});
 wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\scenario.arc",root);SjFileCrc(p,sgScSize,sgScCrc);swprintf_s(p,L"%s\\storymap.bin",root);SjFileCrc(p,sgMapSize,sgMapCrc);
 testNoStage2=true;char b[200];sprintf_s(b,"seedgen start candidates=%d step=%d list=%d scenario=%u/%08x storymap=%u/%08x",int(sgCand.size()),sgStep,sgList,sgScSize,sgScCrc,sgMapSize,sgMapCrc);FCLog(b);}
static void SgFinish(const char*why){sgDone=true;std::vector<int>ok;for(auto&r:sgRec)if(r.second.status==1)ok.push_back(r.first);std::sort(ok.begin(),ok.end());
 wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\seeds.idx",sgDir.c_str());FILE*f=nullptr;bool wrote=false;
 if(!_wfopen_s(&f,p,L"wb")&&f){uint32_t head[5]={sgScSize,sgScCrc,sgMapSize,sgMapCrc,uint32_t(ok.size())};fwrite("RKSD0003",1,8,f);fwrite(head,4,5,f);
  for(int g:ok){auto&r=sgRec[g];uint32_t e[6]={uint32_t(g),r.size,r.crc,uint32_t(r.img),r.imgSize,r.imgCrc};fwrite(e,4,6,f);fwrite(r.style,1,SJ_STYLE,f);}fwrite("RKSDEND!",1,8,f);wrote=fclose(f)==0;}
 std::unordered_set<int>imgUsed;for(int g:ok)imgUsed.insert(sgRec[g].img);int dropped=0;                                   // 어느 씨앗도 가리키지 않는 짝은 지운다
 for(int g:sgImgOwn)if(!imgUsed.count(g)){swprintf_s(p,L"%s\\p%d.sav",sgDir.c_str(),g);if(DeleteFileW(p))dropped++;}
 swprintf_s(p,L"%s\\seeds-diag.tsv",sgDir.c_str());f=nullptr;int failed=0;
 if(!_wfopen_s(&f,p,L"w")&&f){fprintf(f,"gid\torder\tchapter\tdepth\tstatus\tbytes\tcrc\timg\timg_bytes\trt\treason\tsound\tstyle\n");
  for(int g:sgCand){int n=fcGidNode[g];auto it=sgRec.find(g);int st=it==sgRec.end()?0:it->second.status;if(st!=1)failed++;char sy[200]="";if(st==1)SjStyleText(it->second.style,sy,sizeof sy);
   fprintf(f,"%d\t%d\t%d\t%d\t%s\t%u\t%08x\t%d\t%u\t%d\t%s\t%s\t%s\n",g,fcNodes[n].order,fcNodes[n].chapter,sgDepth[g],st==1?"ok":st<0?"failed":"not_reached",st==1?it->second.size:0u,st==1?it->second.crc:0u,
    it==sgRec.end()?-1:it->second.img,it==sgRec.end()?0u:it->second.imgSize,it==sgRec.end()?-1:it->second.rt,
    it==sgRec.end()?"not_reached":it->second.why.c_str(),it==sgRec.end()?"":it->second.sound.c_str(),sy);}fclose(f);}
 char b[240];sprintf_s(b,"seedgen done why=%s seeds=%d failed=%d candidates=%d jumps=%d index=%d images=%d dropped=%d ms=%.0f",why,int(ok.size()),failed,int(sgCand.size()),sgJumps,int(wrote),int(sgImgOwn.size())-dropped,dropped,Ms(sgT0));FCLog(b);}
// 게임 창 시계: 타이틀이 뜬 뒤 1.5초, 도착 뒤 0.4초가 지나면 다음 후보로 점프(지도 점프와 같은 FCPrepare + 멈춤 깃발, 덮개 없음)
static void CALLBACK SgTimer(HWND h,UINT,UINT_PTR id,DWORD){if(sgDone){KillTimer(h,id);return;}
 if(sgAbort){KillTimer(h,id);SgFinish("image_restore");return;}
 ULONGLONG now=GetTickCount64();if(!titleReady||now-titleShownTick<1500||!FCLoad())return;if(!sgStarted)SgStart();
 if(sgBusy){if(now-sgJumpTick>900000){SgFail(sgTarget,"timeout");sgBusy=false;KillTimer(h,id);SgFinish("timeout");}return;}
 if(now-sgArriveTick<400||fcLoading||fcOpen)return;
 int next=-1;for(int g:sgCand)if(!sgRec.count(g)){next=g;break;}
 if(next<0){KillTimer(h,id);SgFinish("ok");return;}
 if(!FCPrepare(fcGidNode[next],false,true)){SgFail(next,"prepare");return;}
 sgTarget=next;sgBusy=true;sgJumpTick=now;sgJumps++;int left=0;for(int g:sgCand)if(!sgRec.count(g))left++;
 char b[160];sprintf_s(b,"seedgen jump n=%d order=%d gid=%d depth=%d left=%d",sgJumps,fcNodes[fcGidNode[next]].order,next,sgDepth[next],left);FCLog(b);*(int*)0x49467c=1;}
static void SeedGenAttach(HWND h){if(sgOn&&h)SetTimer(h,SG_TIMER,200,SgTimer);}
// ---- FCVar 의 FV_HERE 쓰기마다(도착 처리보다 앞)
static void SeedHere(int id){
 if(sjHistArmed){sjHistArmed=false;char b[120];sprintf_s(b,"seed_hist_missed here=%d want=%08x:%d",id,sjHistScript,sjHistIp);FCLog(b);SjStyleRestore();}
 if(sjArrivePending){sjArrivePending=false;sjPendingStage=0;char b[80];sprintf_s(b,"seed_arrive_fallback here=%d",id);FCLog(b);FCArrive(sjGid);}
 FfHere(id);SgHere(id);}
// ---- 도착 처리 끝(FCArrive): 시간 쪼개기, 시험 때 소리 여섯 채널
static LONGLONG sjArrT=0;   // 마지막 도착 시각(op 200 의 since_arrive_ms — 14.3 도착 직후 저장 확인)
static void SeedArrived(int id){char b[700];double total=sjT0?Ms(sjT0):-1.0;sjArrT=Now();
 if(sjPhase==2){sprintf_s(b,"seed_split order=%d seed_gid=%d total_ms=%.0f to_load_ms=%.0f load_ms=%.1f ff_ms=%.0f stub_ms=%.1f heres=%d",flowMark.value,sjGid,total,sjTSched?1000.0*(sjTSched-sjT0)/freq.QuadPart:-1.0,sjLoadMs,1000.0*(Now()-sjTResume)/freq.QuadPart,sjStubMs,ffHeres);FCLog(b);}
 else if(!fcReplay){sprintf_s(b,"jump_split order=%d total_ms=%.0f to_restart_ms=%.0f stub_ms=%.1f heres=%d first_here_ms=%.0f",flowMark.value,total,sjTSched?1000.0*(sjTSched-sjT0)/freq.QuadPart:-1.0,sjStubMs,ffHeres,ffFirst);FCLog(b);}
 if(perf){int k=sprintf_s(b,"ff_profile order=%d top=",flowMark.value);for(int i=0;i<5&&ffFrom[i]>=0;i++)k+=sprintf_s(b+k,sizeof b-k,"%s%d>%d:%.0f",i?",":"",ffFrom[i],ffTo[i],ffMs[i]);FCLog(b);
  if(!fcReplay){char s[512];SjSound(s,sizeof s);sprintf_s(b,"seed_sound at=arrived order=%d mode=%s %s",flowMark.value,sjPhase==2?"seed":"old",s);FCLog(b);
   unsigned char st[SJ_STYLE];SjStyleGet(st);SjStyleText(st,s,sizeof s);sprintf_s(b,"text_style at=arrived order=%d mode=%s %s",flowMark.value,sjPhase==2?"seed":"old",s);FCLog(b);}
  if(ffTraceOn){int part=0;for(size_t i=0;i<ffTrace.size();){int k2=sprintf_s(b,"ff_trace order=%d seed_gid=%d part=%d data=",flowMark.value,sjPhase==2?sjGid:-1,part++);
    for(int c=0;i<ffTrace.size()&&k2<640;c++,i++)k2+=sprintf_s(b+k2,sizeof b-k2,"%s%d:%.0f",c?",":"",ffTrace[i].first,ffTrace[i].second);FCLog(b);}}}
 sjPhase=0;sjGid=-1;
 if(sgOn&&sgBusy&&id==sgTarget){sgBusy=false;sgArriveTick=GetTickCount64();if(!sgRec.count(id))SgFail(id,"not_captured");}}
// ---- 시험 명령
static void SeedEqSave(){char dir[MAX_PATH];if(GetEnvironmentVariableA("RECON_EQ_DIR",dir,MAX_PATH)<=0){FCLog("seed_eq no_dir");return;}CreateDirectoryA(dir,nullptr);
 char p[MAX_PATH+40];sprintf_s(p,"%s\\eq_%d.sav",dir,flowMark.value);DeleteFileA(p);((void(__cdecl*)(const char*))0x41e9b0)(p);   // 처리기를 다시 부르지 않는다(13.4)
 WIN32_FILE_ATTRIBUTE_DATA fa{};bool ok=GetFileAttributesExA(p,GetFileExInfoStandard,&fa)!=0;char b[200];
 long calc=0xa3e0L+long(*(int*)0x4fd858+1)*0xa8+16L*(*(int*)0x4fd864+*(int*)0x4fd868+*(int*)0x4fd86c)+*(int*)0x4fd870;   // 머리가 말하는 파일 크기(묶음 크기 +0xa8 = 0x4fd870)
 sprintf_s(b,"seed_eq_saved order=%d ok=%d bytes=%lu calc=%ld d0=%d dc=%d e0=%d hist=%08x w=%d depth=%d since_arrive_ms=%.0f",flowMark.value,int(ok),ok?fa.nFileSizeLow:0ul,calc,*(int*)0x5123d0,*(int*)0x5123dc,*(int*)0x5123e0,SjHistHash(),SjWCount(),*(int*)0x4fd858,sjArrT?Ms(sjArrT):-1.0);FCLog(b);}
// 이미지 객체의 저장기 표시 칸 [+4] 세기(op 208)와 일부러 「배열 0·원소 -1」 만들기(op 209) — SjImgApply 표시 고르기의 시험(RECON_PERF 만)
static void SjMarks(int op){char b[240];int z[3]={},m1[3]={},ot[3]={},hz=0;bool poisoned=false;char pt='-';int pi=-1;
 static const uintptr_t arrAt[3]={0x5123c4,0x5123c8,0x5123cc},cntAt[3]={0x4fd864,0x4fd868,0x4fd86c};
 auto cnt=[&](int k,uint32_t v){if(v==0)z[k]++;else if(v==0xffffffffu)m1[k]++;else ot[k]++;};
 for(int t=0;t<3;t++){uint32_t*arr=*(uint32_t**)arrAt[t];int n=*(int*)cntAt[t];if(!arr)continue;
  for(int i=0;i<n;i++){uint32_t*e=arr+size_t(i)*4;uint32_t ty=e[1];if(ty<2||ty>5)continue;uint32_t*o=(uint32_t*)(uintptr_t)e[3];if(!o)continue;
   if(op==209&&!poisoned&&ty==5&&o[2]*o[3]*o[4]>0&&o[5]){o[1]=0;((uint32_t*)(uintptr_t)o[5])[1]=0xffffffffu;poisoned=true;pt="ABC"[t];pi=i;}
   cnt(ty==2?0:1,o[1]);
   if(ty==5){uint32_t m=o[2]*o[3]*o[4];for(uint32_t j=0;j<m;j++){uint32_t*el=(uint32_t*)(uintptr_t)o[5+j];if(!el)continue;cnt(2,el[1]);if(o[1]==0&&el[1]==0xffffffffu)hz++;}}}}
 sprintf_s(b,"seed_marks order=%d op=%d str=%d/%d/%d arr=%d/%d/%d elm=%d/%d/%d hazard=%d poison=%c%d",flowMark.value,op,z[0],m1[0],ot[0],z[1],m1[1],ot[1],z[2],m1[2],ot[2],hz,pt,pi);FCLog(b);}
// 그림 표 덤프(op 212)·덧그림 흔적 켜기/끄기(op 210/211) — 도착 화면 4배 차이 진단(RECON_PERF 만). 이름은 자산 꼬리표(ASCII 밖은 ?)
static void SjPicDump(){char b[400];int i=0;
 for(Bitmap*p=*(Bitmap**)0x56a6ac;p&&i<600;p=(Bitmap*)p->next,i++){auto sh=shadows.find(p);auto as=assets.find(p);
  uint32_t crc=p->pixels&&p->pitch>0&&p->h>0?SjCrc(0,p->pixels,size_t(p->pitch)*p->h):0;char nm[96]="";
  if(as!=assets.end()){strncpy_s(nm,as->second.name.c_str(),_TRUNCATE);for(char*c=nm;*c;c++)if((unsigned char)*c<=0x20||(unsigned char)*c>=0x7f)*c='?';}
  sprintf_s(b,"seed_pic i=%d %dx%d f=%d keep=%d crc=%08x sh=%d hd=%d alt=%d mask=%d name=%s",i,p->w,p->h,p->format,p->keep,crc,int(sh!=shadows.end()),
   int(as!=assets.end()&&as->second.hd),int(sh!=shadows.end()&&HasAlt(sh->second.get())),int(p->mask!=nullptr),nm);FCLog(b);}
 sprintf_s(b,"seed_pic_end count=%d shadows=%u",i,unsigned(shadows.size()));FCLog(b);}
static void SeedOp(int op){char b[160];
 if(op==200){SeedEqSave();return;}
 if(op==208||op==209){SjMarks(op);return;}
 if(op==210||op==211){traceFrames=op==210;sprintf_s(b,"seed_trace %d",traceFrames);FCLog(b);return;}
 if(op==212){SjPicDump();return;}
 if(op==201||op==202){sjUse=op==201;sprintf_s(b,"seed_use %d",int(sjUse));FCLog(b);return;}
 if(op>=204&&op<=207){if(op<206)sjDeferArrive=op==204;else sjLoadReal=op==206;sprintf_s(b,"seed_mode defer=%d loadreal=%d",int(sjDeferArrive),int(sjLoadReal));FCLog(b);return;}
 if(op==203){bool ok=SjBundle();sprintf_s(b,"seed_state use=%d bundle=%d seeds=%d",int(sjUse),int(ok),int(sjSeeds.size()));FCLog(b);return;}
 sprintf_s(b,"seed_op %d unknown",op);FCLog(b);}
static void SeedTestJump(int order){int node=order-1;if(node<0||node>=int(fcNodes.size())||fcLoading||fcOpen){FCLog("test_jump refused");return;}
 char b[96];sprintf_s(b,"jump order=%d replay=0",order);FCLog(b);
 if(!FCPrepare(node,false,true)){FCLog("test_jump prepare_failed");return;}
 if(fcReplay){fcReplay=false;fcReplayStage=0;fcTitleBefore[0]=0;}FCCover(true,L"그 자리로 가는 중…");*(int*)0x49467c=1;FCLog("closed_jump");}
