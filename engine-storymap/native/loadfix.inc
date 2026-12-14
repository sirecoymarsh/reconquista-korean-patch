// 1.4 loadfix (설계 14.6, 올림 06): 엔진 불러오기의 항목 되살리기 0x41d580(dst, src, 묶음, 범위)는 객체(형 2~5)마다
//  「이미 불러온 객체인가」를 (묶음 주소+자리) 와 자리를 부호 있는 수로 견주어(cmp·jge) 가른다. 묶음이 2 GB 아래면 늘 jge 쪽(새로 만든다)이다.
//  exe 가 LARGE_ADDRESS_AWARE(Characteristics 0x012f)라 묶음이 2 GB 위에 잡히면 가름이 뒤집혀, 묶음 객체의 [+4](파일의 자리 값, 작은 수)를
//  포인터로 읽고 참조 수를 늘리다 멈춘다. 부르는 곳: 불러오기 셋(0x41e18d·0x41e1c0·0x41e1f3)과 VM 초기화 0x41d2f2.
//  고침: 네 자리의 jge(7d) 를 jmp(eb) 로 — 늘 「새로 만든다」(2 GB 아래와 같은 길). 자리: 문자열 0x41d5d6, 형 3·4 배열 0x41d64e,
//  문자열 배열 0x41d6c9, 그 원소 0x41d784. 프로세스 안에서만(exe 파일은 플레이판과 하드 링크), 네 자리의 두 바이트가 모두 맞을 때만.
//  끄기 RECON_OFF=loadfix. 시험 명령 op 213(RECON_PERF): 2 GB 위 작은 묶음을 0x41d580 으로 되살려 내용을 견주고 0x41c080 으로 놓는다.
static const uintptr_t lfAt[4]={0x41d5d6,0x41d64e,0x41d6c9,0x41d784};static const unsigned char lfRel[4]={0x11,0x11,0x11,0x13};
static int lfApplied=0;static const char*lfWhy="not_run";static uintptr_t lfBadAt=0;static unsigned char lfBad[2]{};
static void LoadfixApply(){
 if(Off(OFF_LOADFIX)){lfWhy="off";return;}
 for(int i=0;i<4;i++){auto p=(const unsigned char*)lfAt[i];if(p[0]!=0x7d||p[1]!=lfRel[i]){lfWhy="mismatch";lfBadAt=lfAt[i];lfBad[0]=p[0];lfBad[1]=p[1];return;}}
 DWORD old=0;if(!VirtualProtect((void*)0x41d000,0x1000,PAGE_EXECUTE_READWRITE,&old)){lfWhy="protect_failed";return;}   // 네 자리 모두 이 쪽 안
 for(int i=0;i<4;i++)*(unsigned char*)lfAt[i]=0xeb;
 DWORD ignored;VirtualProtect((void*)0x41d000,0x1000,old,&ignored);FlushInstructionCache(GetCurrentProcess(),(void*)0x41d5d0,0x1c0);lfApplied=4;lfWhy="ok";}
static void LoadfixLog(){if(!logFile)return;
 if(lfBadAt)fprintf(logFile,"loadfix applied=0 reason=%s at=%08x bytes=%02x%02x\n",lfWhy,unsigned(lfBadAt),lfBad[0],lfBad[1]);
 else fprintf(logFile,"loadfix applied=%d%s%s\n",lfApplied,lfApplied?"":" reason=",lfApplied?"":lfWhy);fflush(logFile);}
// op 213: 작은 묶음 — 문자열 하나(형 2), 수 배열 하나(형 3, 2×1×1), 원소 둘인 문자열 배열 하나(형 5, 2×1×1).
//  파일 꼴(0x41d580 이 읽는 대로): 문자열 [+4]=제 자리 [+8]=길이 [+0xc]=글자, 배열 [+4]=제 자리 [+8,+0xc,+0x10]=크기 [+0x14..]=원소,
//  문자열 배열은 원소 칸이 [+0x18+4i](묶음 안 자리). 되살린 객체: [+0]=참조 수 1, 문자열 [+8]=길이+1·[+0xc]=글자, 배열 [+0x14..]=원소(문자열 배열은 원소 포인터).
static void LoadfixTest(){if(!logFile)return;
 if(!lfApplied){fprintf(logFile,"loadfix_test skipped reason=%s\n",lfWhy);fflush(logFile);return;}
 const size_t N=0x1000;unsigned char*blob=(unsigned char*)VirtualAlloc(nullptr,N,MEM_COMMIT|MEM_RESERVE|MEM_TOP_DOWN,PAGE_READWRITE);
 if(!blob){fprintf(logFile,"loadfix_test alloc_failed err=%lu\n",GetLastError());fflush(logFile);return;}
 auto put=[&](size_t at,uint32_t v){memcpy(blob+at,&v,4);};
 auto str=[&](size_t at,const char*s){size_t n=strlen(s);put(at,1);put(at+4,uint32_t(at));put(at+8,uint32_t(n));memcpy(blob+at+0xc,s,n+1);};
 const uint32_t S=0x10,A=0x40,SA=0x80,E1=0xc0,E2=0x100;
 static const char*sv="loadfix-string",*e1="elem-one",*e2="elem-two-longer";
 str(S,sv);str(E1,e1);str(E2,e2);
 put(A,1);put(A+4,A);put(A+8,2);put(A+0xc,1);put(A+0x10,1);put(A+0x14,0x12345678u);put(A+0x18,0x9abcdef0u);
 put(SA,1);put(SA+4,SA);put(SA+8,2);put(SA+0xc,1);put(SA+0x10,1);put(SA+0x14,0);put(SA+0x18,E1);put(SA+0x1c,E2);
 bool high=uintptr_t(blob)>=0x80000000u;
 bool flip=int32_t(uintptr_t(blob)+S)<int32_t(S);   // 고치지 않은 가름이 「이미 불러옴」으로 갈 묶음인가(= 2 GB 위)
 uint32_t src[3][4]={{0x11111111u,2,S,0},{0x22222222u,3,A,0},{0x33333333u,5,SA,0}},dst[3][4]{};
 for(int i=0;i<3;i++)((void(__cdecl*)(void*,const void*,void*,int))0x41d580)(dst[i],src[i],blob,1);
 auto inBlob=[&](uint32_t p){return p>=uintptr_t(blob)&&p<uintptr_t(blob)+N;};
 auto strOk=[&](uint32_t p,const char*s){if(!p||inBlob(p))return false;auto o=(const uint32_t*)(uintptr_t)p;return o[0]==1&&o[2]==strlen(s)+1&&!strcmp((const char*)(o+3),s);};
 bool hdr=true;for(int i=0;i<3;i++)hdr=hdr&&dst[i][0]==src[i][0]&&dst[i][1]==src[i][1]&&dst[i][2]==1;
 bool okS=strOk(dst[0][3],sv);uint32_t mS;memcpy(&mS,blob+S+4,4);okS=okS&&mS==dst[0][3];   // 되살린 뒤 묶음 객체의 [+4] 는 새 객체 자리
 auto oa=(const uint32_t*)(uintptr_t)dst[1][3];bool okA=oa&&!inBlob(dst[1][3])&&oa[0]==1&&oa[2]==2&&oa[3]==1&&oa[4]==1&&oa[5]==0x12345678u&&oa[6]==0x9abcdef0u;
 auto os=(const uint32_t*)(uintptr_t)dst[2][3];bool okSA=os&&!inBlob(dst[2][3])&&os[0]==1&&os[2]==2&&os[3]==1&&os[4]==1&&strOk(os[5],e1)&&strOk(os[6],e2);
 for(int i=0;i<3;i++)((void(__cdecl*)(void*))0x41c080)(dst[i]);
 VirtualFree(blob,0,MEM_RELEASE);
 fprintf(logFile,"loadfix_test blob=%p high=%d flip=%d hdr=%d str=%d arr=%d sarr=%d ok=%d\n",(void*)blob,int(high),int(flip),int(hdr),int(okS),int(okA),int(okSA),int(hdr&&okS&&okA&&okSA&&high));fflush(logFile);}
