// 1.4 2단계 d2dbacklog (설계 6절): 새 기록 화면. RECON_OFF=d2dbacklog 이면 원작 기록(history.mjo)과 지금의 점프(backlog.inc) 그대로.
//
// 기록의 원천(6.1)
//  - blLog = 지도 노드 번호의 고리(3000). 평소 진행에서 FCMark 가 쪽(kind 0)을 찍을 때 덧붙인다. 그 앞 쪽과 이 쪽 사이의 부모
//    사슬에 고른 선택지(kind 2)가 있으면 표시 줄로 먼저 넣는다(FCMark 가 선택지 노드를 직접 찍어도 같은 줄은 한 번만).
//  - 점프 도착(FCArrive) 직후에는 비우고, 길의 앞쪽 쪽을 부모 사슬로 거슬러 최대 200개 채운다(상태가 그 길로 만들어졌다).
//  - 보통 불러오기(엔진 고리 결과 2)·새로 시작(5)에서는 비운다. 저장 안의 엔진 기록 버퍼 글은 점프 없는 줄로 보인다.
//  - 화면은 열 때 엔진 기록 버퍼(HistRecords, 저장에도 실린다)의 쪽과 맞춰 짠다: 버퍼의 쪽이 blLog 의 다음 노드의 글과 같으면
//    그 노드(점프 줄), 지도에 없는 글(스태프 룸 st_* 등)이면 점프 없는 줄. 점프 대상은 언제나 노드 번호다(글 대조로 고르지 않는다).
// 들머리(6.3): 콘솔 대본이 @ret=6 으로 history.mjo 를 부르는 세 길 — PgUp(ConsoleKey), 글 상자 「기록」 단추($click@CONSOLE),
//  휠 위($mroll@CONSOLE) — 과 선택지 대기의 휠(menu.mjo: $1ceab3b0=3 → history). 가로채서 원작 호출을 되돌리고(@is_select 0, 대기가
//  이어진다) WM_APP+88 을 보내 그 메시지에서 모달을 연다. D2D 를 못 만들면 원작으로(ConsoleChoose(6)).
// 이동(6.4): FCPrepare(node,false,false) + *(int*)0x49467c=1 (BacklogJump 와 같다. 1단계가 켜져 있으면 씨앗으로 간다).
// 음성(6.5): 1순위 storymap-voice.bin(tools\build_voice_index.py, 지도 CRC 가 맞을 때만), 2순위 엔진 기록 버퍼의 쪽에 실린 \v 기록.
//  재생은 엔진이 글의 \v 부호를 틀 때 부르는 0x4332c0(이름, 채널 0, 0, 0, 0): 음성 켬·음량 설정을 엔진이 본다. 파일이 없으면
//  (0x43e030 로 .wav·.ogg 를 먼저 찾는다) 조용히 넘어간다. 멈춤은 그 핸들([0x569618])을 0x447b50 로.
// 시험(RECON_PERF, WM_APP+80 op 220~239, lParam = 인자): 아래 BlTest.

static const UINT WM_BLOPEN=WM_APP+88;
static const int BL_CAP=3000,BL_REFILL=200;
static const UINT BL_ANIM_TIMER=0x7e71,BL_TEST_TIMER=0x7e72;
static std::vector<int> blRing;static int blHead=0,blCount=0,blLastPage=-1,blOrigin=0;   // blOrigin: 0 시작, 1 점프로 채움, 2 불러오기
static bool BlOn(){return !Off(OFF_D2DBACKLOG);}
// 한 줄을 버퍼에 다 만들어 한 번에 쓴다(CRT 는 호출 하나만 잠근다 — 나눠 쓰면 다른 스레드의 로그 줄이 끼어든다)
static void BlLog(const char*fmt,...){if(!logFile)return;char b[4096]="bl_";va_list a;va_start(a,fmt);int n=vsnprintf(b+3,sizeof b-4,fmt,a);va_end(a);if(n<0)return;n=std::min(n+3,int(sizeof b)-2);b[n]='\n';b[n+1]=0;fputs(b,logFile);fflush(logFile);}
static void BlPush(int n){if(blRing.empty())blRing.assign(BL_CAP,-1);if(blCount<BL_CAP){blRing[(blHead+blCount)%BL_CAP]=n;blCount++;}else{blRing[blHead]=n;blHead=(blHead+1)%BL_CAP;}}
static int BlAt(int i){return blRing[(blHead+i)%BL_CAP];}   // 0 = 가장 오래된 것
static void BlClear(int origin,const char*why){int had=blCount;blHead=blCount=0;blLastPage=-1;blOrigin=origin;BlLog("clear why=%s had=%d",why,had);}

// FCMark(flow.inc) 에서: n = 지금 찍힌 노드
static void BlMark(int n){if(!BlOn()||n<0||n>=int(fcNodes.size()))return;const auto&nd=fcNodes[n];
 if(nd.kind==2){if(!blCount||BlAt(blCount-1)!=n)BlPush(n);return;}
 if(nd.kind!=0||(blCount&&BlAt(blCount-1)==n))return;   // 같은 쪽을 두 번(도착 처리와 here)
 if(blLastPage>=0){int stop=fcNodes[blLastPage].gid,g=nd.gid>=0&&nd.gid<int(fcCode.size())?fcCode[nd.gid].parent:-1,opts[8],no=0;bool reached=false;
  for(int k=0;g>=0&&k<4096;k++){if(g==stop){reached=true;break;}int m=fcGidNode[g];if(m>=0){int kd=fcNodes[m].kind;if(kd==0)break;if(kd==2&&no<8)opts[no++]=m;}g=fcCode[g].parent;}
  if(reached)for(int i=no-1;i>=0;i--){int m=opts[i];bool have=false;for(int b=blCount-1;b>=0&&b>=blCount-8;b--){int e=BlAt(b);if(e==m){have=true;break;}if(fcNodes[e].kind==0)break;}if(!have)BlPush(m);}}
 BlPush(n);blLastPage=n;}
// FCArrive(flow.inc) 에서, 도착 쪽을 찍기 전에: 길의 앞쪽 쪽 최대 200개(그 사이의 고른 선택지와 함께)
static void BlArrive(int gid){if(!BlOn()||gid<0||gid>=int(fcGidNode.size())||fcCode.empty())return;BlClear(1,"arrive");
 std::vector<int> back;int pages=0,opts=0;bool page=false;int g=fcCode[gid].parent;
 for(int k=0;g>=0&&k<int(fcCode.size());k++){int m=fcGidNode[g];if(m>=0){int kd=fcNodes[m].kind;if(kd==0){if(pages>=BL_REFILL)break;back.push_back(m);pages++;page=true;}else if(kd==2&&page){back.push_back(m);opts++;}}g=fcCode[g].parent;}
 for(auto it=back.rbegin();it!=back.rend();++it)BlPush(*it);
 for(int i=blCount-1;i>=0;i--)if(fcNodes[BlAt(i)].kind==0){blLastPage=BlAt(i);break;}
 int t=fcGidNode[gid];BlLog("refill pages=%d opts=%d target=%d",pages,opts,t>=0?fcNodes[t].order:-1);}
// FCLoop(flow.inc) 에서: 엔진 고리의 결과. 2 = 저장 불러오기, 5 = 대본 처음부터(타이틀·새로 시작). 우리 점프(fcLoading) 는 빼고.
static void BlLoopResult(int result){if(!BlOn()||fcLoading)return;if(result==2)BlClear(2,"load");else if(result==5)BlClear(0,"restart");}

// ------------------------------------------------------------------------------------------------ 음성 표
static std::unordered_map<int,std::string> blVoiceByOrder;static int blVoiceState=0;   // 0 안 읽음, 1 씀, -1 없음·틀림
static void BlVoiceTable(){if(blVoiceState)return;blVoiceState=-1;wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\storymap-voice.bin",root);
 auto readAll=[](const wchar_t*path,std::vector<unsigned char>&d){FILE*f=nullptr;if(_wfopen_s(&f,path,L"rb")||!f)return false;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);if(n<=0||n>64*1024*1024){fclose(f);return false;}d.resize(size_t(n));bool ok=fread(d.data(),1,d.size(),f)==d.size();fclose(f);return ok;};
 std::vector<unsigned char> v,m;if(!readAll(p,v)){BlLog("voice_table none");return;}
 using CrcFn=DWORD(WINAPI*)(DWORD,const void*,ULONG);auto crc=(CrcFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlComputeCrc32");
 wchar_t mp[MAX_PATH];swprintf_s(mp,L"%s\\storymap.bin",root);DWORD mapCrc=0;if(crc&&readAll(mp,m))mapCrc=crc(0,m.data(),ULONG(m.size()));
 if(v.size()<16||memcmp(v.data(),"RKSV0001",8)){BlLog("voice_table bad_magic");return;}
 uint32_t want,count;memcpy(&want,v.data()+8,4);memcpy(&count,v.data()+12,4);
 if(!crc||want!=mapCrc){BlLog("voice_table map_crc_mismatch table=%08x map=%08lx",want,(unsigned long)mapCrc);return;}
 size_t at=16;for(uint32_t i=0;i<count;i++){if(at+5>v.size()){blVoiceByOrder.clear();BlLog("voice_table short");return;}int order;memcpy(&order,v.data()+at,4);int n=v[at+4];at+=5;if(at+size_t(n)>v.size()){blVoiceByOrder.clear();BlLog("voice_table short");return;}blVoiceByOrder[order].assign((const char*)v.data()+at,size_t(n));at+=size_t(n);}
 blVoiceState=1;BlLog("voice_table ok n=%u map=%08lx",count,(unsigned long)mapCrc);}
static std::string BlVoiceOf(int n){if(blVoiceState!=1||n<0)return {};auto it=blVoiceByOrder.find(fcNodes[n].order);return it==blVoiceByOrder.end()?std::string():it->second;}

// ------------------------------------------------------------------------------------------------ 줄 짜기
struct BlEng{std::wstring text,letters,nameless;std::string voice;};
struct BlLine{int node=-1,kind=0,src=0;bool jump=false;std::wstring speaker,text,search;std::string voice;float top=0,h=0;};
static std::vector<BlLine> blLines;static float blContentH=0;static std::unordered_set<std::wstring> blOptLetters;static bool blOptBuilt=false;
// 엔진 기록 버퍼의 쪽(새것 먼저): \p 기록이 쪽의 시작, 글 기록(\ 로 시작하지 않음)을 HistPage 와 같이 풀고, \v<채널><이름> 이 음성
static std::vector<BlEng> BlEnginePages(){std::vector<BlEng> out;cproto::ReadHangul();auto obj=((const unsigned char*(__cdecl*)())0x41d570)();auto recs=HistRecords();if(recs.empty())return out;
 std::string raw,voice;bool any=false;
 auto flush=[&](){if(!any)return;std::string clean;for(size_t k=0;k<raw.size();k++){unsigned char c=(unsigned char)raw[k];if(c=='\\'&&k+1<raw.size()){k++;continue;}if(c<0x20)continue;clean+=char(c);if(((c>=0x81&&c<=0x9f)||(c>=0xe0&&c<=0xfc))&&k+1<raw.size())clean+=raw[++k];}
  BlEng e;e.text=cproto::Decode(clean.data(),int(clean.size()));e.letters=Letters(e.text);auto rest=BacklogNameless(e.text);if(!rest.empty())e.nameless=Letters(rest);e.voice=voice;out.push_back(std::move(e));raw.clear();voice.clear();any=false;};
 for(int k=int(recs.size())-1;k>=0;k--){auto r=recs[size_t(k)];const char*t=(const char*)obj+r.start;int n=r.end-r.start;if(n<=0)continue;   // 오래된 것부터(읽은 순서)
  if(n>=2&&t[0]=='\\'&&t[1]=='p'){flush();any=true;continue;}
  if(t[0]=='\\'){if(n>=4&&t[1]=='v'&&voice.empty()){voice.assign(t+3,size_t(n-3));while(!voice.empty()&&voice.back()=='\0')voice.pop_back();}any=true;continue;}
  raw.append(t,size_t(n));any=true;}
 flush();std::reverse(out.begin(),out.end());return out;}
// 엔진 쪽 e 가 노드 n 의 글인가(BacklogPick 의 맞음 규칙: 글자만, 앞부분 맞음은 두 글자 이상. 짧은 줄은 글자가 같을 때)
static bool BlSame(const BlEng&e,int n){const auto&nd=fcNodes[n];std::wstring a=Letters(nd.text);
 if(nd.kind==2)return !a.empty()&&e.letters==a;
 std::wstring b=Letters(nd.speaker+nd.text);
 auto hit=[&](const std::wstring&p){for(const std::wstring*tp:{&a,&b}){const auto&t=*tp;if(p==t)return true;if(p.size()>=2&&t.size()>=2&&(p.compare(0,t.size(),t)==0||(t.size()>p.size()&&t.compare(0,p.size(),p)==0)))return true;}return false;};
 return hit(e.letters)||(!e.nameless.empty()&&hit(e.nameless));}
static bool BlUnmapped(const BlEng&e){if(e.letters.size()<2)return false;if(BacklogPick(e.letters)>=0)return false;if(!e.nameless.empty()&&BacklogPick(e.nameless)>=0)return false;
 if(!blOptBuilt){blOptBuilt=true;for(auto&n:fcNodes)if(n.kind==2){auto l=Letters(n.text);if(!l.empty())blOptLetters.insert(l);}}
 return !blOptLetters.count(e.letters);}
static const float BL_X0=56,BL_X1=742,BL_Y0=58,BL_Y1=546,BL_NAME_R=176,BL_TEXT_X=190,BL_TEXT_R=698,BL_ICON_X=716,BL_PAD=7,BL_TEXT_PX=14.f,BL_NAME_PX=12.5f,BL_BAR_X=750;
static float blLine1=18;   // 한 줄 높이(논리 px)
static void BlLayout(){blContentH=0;IDWriteTextFormat*f=FCFmt(false,BL_TEXT_PX,0,true,false);
 if(f){if(auto*one=FCLayoutText(L"\xAC00",f,4000.f,200.f))blLine1=std::max(8.f,one->h);}
 for(auto&L:blLines){float th=blLine1;if(f&&!L.text.empty()){if(auto*e=FCLayoutText(L.text,f,BL_TEXT_R-BL_TEXT_X,10000.f))th=std::max(blLine1,e->h);}L.top=blContentH;L.h=th+2*BL_PAD;blContentH+=L.h;}}
static int blStatJump=0,blStatText=0,blStatOpt=0,blStatVoice=0;
static void BlBuild(){LONGLONG t0=Now();if(!FCLoad())return;BacklogBuildIndex();BlVoiceTable();auto eng=BlEnginePages();std::vector<BlLine> out;int j=0,engUsed=0;
 auto nodeLine=[&](int n,const BlEng*e){BlLine L;L.node=n;L.kind=fcNodes[n].kind;L.jump=true;L.speaker=fcNodes[n].speaker;L.text=fcNodes[n].text;L.voice=BlVoiceOf(n);if(L.voice.empty()&&e)L.voice=e->voice;return L;};
 auto engLine=[&](const BlEng&e,int src){BlLine L;L.src=src;L.text=e.text;L.voice=e.voice;return L;};
 for(size_t i=0;i<eng.size();i++){const auto&e=eng[i];int k=-1,pages=0;
  for(int t=j;t<blCount&&pages<=6;t++){int n=BlAt(blCount-1-t);if(BlSame(e,n)){k=t;break;}if(fcNodes[n].kind==0)pages++;}
  if(k>=0){for(int t=j;t<=k;t++)out.push_back(nodeLine(BlAt(blCount-1-t),t==k?&e:nullptr));j=k+1;engUsed++;continue;}
  if(j>=blCount){if(blOrigin==1&&blCount>0)break;if(!e.text.empty())out.push_back(engLine(e,BlUnmapped(e)?1:2));continue;}   // 점프로 채운 목록 앞(200쪽 밖)은 보이지 않는다
  if(BlUnmapped(e))out.push_back(engLine(e,1));}
 for(int t=j;t<blCount;t++)out.push_back(nodeLine(BlAt(blCount-1-t),nullptr));
 std::reverse(out.begin(),out.end());blLines=std::move(out);
 blStatJump=blStatText=blStatOpt=blStatVoice=0;
 for(auto&L:blLines){std::wstring s=L.speaker+L" "+L.text;for(auto&c:s)c=(wchar_t)towlower(c);L.search=std::move(s);if(L.kind==2)blStatOpt++;else if(L.jump)blStatJump++;else blStatText++;if(!L.voice.empty())blStatVoice++;}
 if(FCD2DEnsureFactories())BlLayout();
 BlLog("build lines=%d jump=%d text=%d opts=%d voice=%d log=%d origin=%d engine=%d engine_used=%d ms=%.2f",int(blLines.size()),blStatJump,blStatText,blStatOpt,blStatVoice,blCount,blOrigin,int(eng.size()),engUsed,Ms(t0));}

// ------------------------------------------------------------------------------------------------ 상태
static int blSel=-1,blHot=-1,blVia=0;static float blScroll=0,blTarget=0;static bool blAnim=false,blDrag=false,blSearchOn=false,blQueued=false;static float blDragOff=0;static LONGLONG blAnimT=0;
static std::wstring blQuery;static std::vector<int> blHits;static int blHitAt=-1;static std::vector<float> blFrames;static int blTestLeft=0,blTestDir=-1,blTestStep=0;
static const char*blCloseWhy="";
static float BlViewH(){return BL_Y1-BL_Y0;}
static float BlMaxScroll(){return std::max(0.f,blContentH-BlViewH());}
static void BlRedraw(){if(fcWindow)InvalidateRect(fcWindow,nullptr,FALSE);}
static void BlAnimate(){if(!blAnim){blAnim=true;blAnimT=Now();SetTimer(fcWindow,BL_ANIM_TIMER,8,nullptr);}BlRedraw();}
static void BlScrollTo(float y,bool smooth=true){blTarget=std::clamp(y,0.f,BlMaxScroll());if(!smooth){blScroll=blTarget;BlRedraw();return;}BlAnimate();}
static void BlEnsureVisible(int i){if(i<0||i>=int(blLines.size()))return;const auto&L=blLines[size_t(i)];float t=blTarget;if(L.top<t)t=L.top-4;else if(L.top+L.h>t+BlViewH())t=L.top+L.h-BlViewH()+4;if(t!=blTarget)BlScrollTo(t);}
static void BlSelect(int i,bool visible=true){if(blLines.empty())return;i=std::clamp(i,0,int(blLines.size())-1);if(i!=blSel)FCSound("on",true);blSel=i;if(visible)BlEnsureVisible(i);BlRedraw();}
static int BlLineAt(float ly){if(ly<BL_Y0||ly>BL_Y1||blLines.empty())return -1;float cy=ly-BL_Y0+blScroll;
 int lo=0,hi=int(blLines.size())-1;while(lo<hi){int mid=(lo+hi+1)/2;if(blLines[size_t(mid)].top<=cy)lo=mid;else hi=mid-1;}
 const auto&L=blLines[size_t(lo)];return cy>=L.top&&cy<L.top+L.h?lo:-1;}
static int BlPageLines(){if(blLines.empty())return 1;int a=BlLineAt(BL_Y0+1),b=BlLineAt(BL_Y1-1);if(a<0)a=0;if(b<0)b=int(blLines.size())-1;return std::max(1,b-a);}

// ------------------------------------------------------------------------------------------------ 음성
static int blVoiceHandle=0,blVoiceLine=-1;
static bool BlVoicePlaying(){int h=*(int*)0x569618;return blVoiceHandle&&h==blVoiceHandle&&((int(__cdecl*)(int))0x447bd0)(h)!=0;}
static void BlVoiceStop(const char*why){int&h=*(int*)0x569618;if(blVoiceHandle&&h==blVoiceHandle){((void(__cdecl*)(int))0x447b50)(h);h=0;BlLog("voice stop why=%s handle=%d",why,blVoiceHandle);}blVoiceHandle=0;blVoiceLine=-1;}
static void BlVoicePlay(int idx,const char*nameOverride=nullptr){if(idx<0||idx>=int(blLines.size()))return;const auto&L=blLines[size_t(idx)];std::string name=nameOverride?nameOverride:L.voice;int order=L.node>=0?fcNodes[L.node].order:-1;
 BlVoiceStop("other");
 if(name.empty()){BlLog("voice none idx=%d order=%d",idx,order);return;}
 DWORD nameCrc=0;{using CrcFn=DWORD(WINAPI*)(DWORD,const void*,ULONG);static auto crc=(CrcFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlComputeCrc32");if(crc)nameCrc=crc(0,name.data(),ULONG(name.size()));}
 auto exists=(int(__cdecl*)(const char*))0x43e030;std::string wav=name+".wav",ogg=name+".ogg";
 if(!exists(wav.c_str())&&!exists(ogg.c_str())){BlLog("voice missing idx=%d order=%d name_crc=%08lx",idx,order,(unsigned long)nameCrc);return;}
 bool on=*(int*)0x566a7c!=0&&*(int*)0x565b08!=0;
 ((void(__cdecl*)(const char*,int,int,int,int))0x4332c0)(name.c_str(),0,0,0,0);
 int h=*(int*)0x569618;int st=h?((int(__cdecl*)(int))0x447bd0)(h):0;blVoiceHandle=h;blVoiceLine=h?idx:-1;
 BlLog("voice play idx=%d order=%d name_crc=%08lx setting_on=%d handle=%d state=%d",idx,order,(unsigned long)nameCrc,int(on),h,st);BlRedraw();}

// ------------------------------------------------------------------------------------------------ 그리기
static ID2D1PathGeometry*blSpkGeo=nullptr,*blWaveGeo=nullptr,*blDiaGeo=nullptr;   // 공장 자원(창이 바뀌어도 그대로). 끝낼 때 놓지 않는다(FCAbandon 과 같은 까닭)
static void BlGeo(){if(blSpkGeo||!fcD2DFac)return;
 auto make=[&](ID2D1PathGeometry*&g,auto&&fill){if(FAILED(fcD2DFac->CreatePathGeometry(&g)))return;ID2D1GeometrySink*s=nullptr;if(SUCCEEDED(g->Open(&s))&&s){fill(s);s->Close();s->Release();}};
 make(blSpkGeo,[](ID2D1GeometrySink*s){s->BeginFigure({-4.6f,-1.7f},D2D1_FIGURE_BEGIN_FILLED);s->AddLine({-2.1f,-1.7f});s->AddLine({1.0f,-4.4f});s->AddLine({1.0f,4.4f});s->AddLine({-2.1f,1.7f});s->AddLine({-4.6f,1.7f});s->EndFigure(D2D1_FIGURE_END_CLOSED);});
 make(blWaveGeo,[](ID2D1GeometrySink*s){s->BeginFigure({2.7f,-2.1f},D2D1_FIGURE_BEGIN_HOLLOW);s->AddArc(D2D1::ArcSegment({2.7f,2.1f},D2D1::SizeF(2.7f,2.7f),0,D2D1_SWEEP_DIRECTION_CLOCKWISE,D2D1_ARC_SIZE_SMALL));s->EndFigure(D2D1_FIGURE_END_OPEN);
  s->BeginFigure({4.2f,-3.9f},D2D1_FIGURE_BEGIN_HOLLOW);s->AddArc(D2D1::ArcSegment({4.2f,3.9f},D2D1::SizeF(4.8f,4.8f),0,D2D1_SWEEP_DIRECTION_CLOCKWISE,D2D1_ARC_SIZE_SMALL));s->EndFigure(D2D1_FIGURE_END_OPEN);});
 make(blDiaGeo,[](ID2D1GeometrySink*s){s->BeginFigure({0,-3.4f},D2D1_FIGURE_BEGIN_FILLED);s->AddLine({3.4f,0});s->AddLine({0,3.4f});s->AddLine({-3.4f,0});s->EndFigure(D2D1_FIGURE_END_CLOSED);});}
static void BlShape(ID2D1PathGeometry*g,float x,float y,COLORREF c,bool fill,float stroke=0.9f){if(!g||!fcRT)return;D2D1_MATRIX_3X2_F base;fcRT->GetTransform(&base);fcRT->SetTransform(D2D1::Matrix3x2F::Translation(x,y)*base);fcBrush->SetColor(FCCol(c));if(fill)fcRT->FillGeometry(g,fcBrush.Get());else fcRT->DrawGeometry(g,fcBrush.Get(),stroke);fcRT->SetTransform(base);}
static void BlDrawLine(int i,float y){const auto&L=blLines[size_t(i)];
 if(i==blSel){D2DFill(BL_X0,y,BL_X1,y+L.h,RGB(255,244,232),.085f);D2DFill(BL_X0,y+3,BL_X0+2.2f,y+L.h-3,FC_LEAF,.95f);}
 else if(i==blHot)D2DFill(BL_X0,y,BL_X1,y+L.h,RGB(255,244,232),.04f);
 float ty=y+BL_PAD,mid=ty+blLine1*.5f;COLORREF tc=L.jump?FC_WHITE:RGB(172,170,178);
 if(L.kind==2){BlShape(blDiaGeo,BL_TEXT_X-9,mid,FC_PROMPT,true);tc=FC_PROMPT;}
 else if(!L.speaker.empty())D2DText(L.speaker,BL_NAME_R,mid,false,BL_NAME_PX,FC_NAME,2,true,BL_NAME_R-BL_X0-12);
 IDWriteTextFormat*f=FCFmt(false,BL_TEXT_PX,0,true,false);const FCLayEntry*e=L.text.empty()?nullptr:FCLayoutText(L.text,f,BL_TEXT_R-BL_TEXT_X,10000.f);
 if(e&&e->lay){
  if(!blQuery.empty()){size_t off=L.speaker.size()+1;for(size_t p=L.search.find(blQuery,off);p!=std::wstring::npos;p=L.search.find(blQuery,p+1)){DWRITE_HIT_TEST_METRICS m[8];UINT32 got=0;
    if(SUCCEEDED(e->lay->HitTestTextRange(UINT32(p-off),UINT32(blQuery.size()),0,0,m,8,&got)))for(UINT32 k=0;k<got;k++)D2DFill(BL_TEXT_X+m[k].left,ty+m[k].top,BL_TEXT_X+m[k].left+m[k].width,ty+m[k].top+m[k].height,FC_PROMPT,blHitAt>=0&&blHitAt<int(blHits.size())&&blHits[size_t(blHitAt)]==i?.5f:.26f);}}
  fcBrush->SetColor(D2D1::ColorF(0,0,0,1));fcRT->DrawTextLayout(D2D1::Point2F(BL_TEXT_X+0.9f,ty+0.9f),e->lay.Get(),fcBrush.Get());
  fcBrush->SetColor(FCCol(tc));fcRT->DrawTextLayout(D2D1::Point2F(BL_TEXT_X,ty),e->lay.Get(),fcBrush.Get());}
 if(!L.voice.empty()){bool playing=i==blVoiceLine&&BlVoicePlaying();COLORREF c=playing?FC_LEAF:i==blSel?FC_WHITE:FC_DIM;BlShape(blSpkGeo,BL_ICON_X,mid,c,true);BlShape(blWaveGeo,BL_ICON_X,mid,c,false,0.9f);}}
static void BlDraw(){BlGeo();
 if(auto sb=FCSceneBitmap())D2DPic(sb,0,0,800,600);
 D2DDim(0,0,800,600,200);
 D2DText(L"기록",BL_X0+6,32,true,17,FC_WHITE,0,true);
 wchar_t cnt[48];swprintf_s(cnt,L"%d줄",int(blLines.size()));D2DText(cnt,BL_X0+50,33.5f,false,10.5f,FC_DIM,0,false);
 D2DText(L"Enter 그 대사로 · Space 음성 · Ctrl+F 찾기 · Esc 닫기",BL_X1,33.5f,false,10.5f,FC_DIM,2,false);
 D2DFill(BL_X0,BL_Y0-9,BL_X1,BL_Y0-8.4f,RGB(96,90,100));
 if(blLines.empty())D2DText(L"아직 기록이 없습니다",400,300,false,13,FC_DIM,1,false);
 else{fcRT->PushAxisAlignedClip(D2D1::RectF(BL_X0-4,BL_Y0-6,BL_X1+4,BL_Y1+6),D2D1_ANTIALIAS_MODE_ALIASED);
  int lo=0,hi=int(blLines.size())-1;while(lo<hi){int mid=(lo+hi+1)/2;if(blLines[size_t(mid)].top<=blScroll)lo=mid;else hi=mid-1;}
  for(int i=lo;i<int(blLines.size());i++){float y=BL_Y0+blLines[size_t(i)].top-blScroll;if(y>BL_Y1+4)break;BlDrawLine(i,y);}
  fcRT->PopAxisAlignedClip();
  float vh=BlViewH();if(blContentH>vh){float th=std::max(24.f,vh*vh/blContentH),tt=BL_Y0+(vh-th)*(blScroll/std::max(1.f,BlMaxScroll()));
   D2DFill(BL_BAR_X,BL_Y0,BL_BAR_X+4.5f,BL_Y1,RGB(255,255,255),.06f);D2DFill(BL_BAR_X,tt,BL_BAR_X+4.5f,tt+th,RGB(255,244,232),blDrag?.5f:.3f);}}
 D2DFill(BL_X0,BL_Y1+8.4f,BL_X1,BL_Y1+9,RGB(96,90,100));
 if(blSearchOn){D2DText(L"찾기",BL_X0+6,566,false,11,FC_PROMPT,0,false);
  wchar_t hb[64];if(blQuery.empty())hb[0]=0;else if(blHits.empty())wcscpy_s(hb,L"없음");else swprintf_s(hb,L"%d / %d",blHitAt+1,int(blHits.size()));
  D2DText(hb,BL_X0+312,566,false,11,FC_WHITE,0,false);D2DText(L"Enter 위로 · Shift+Enter 아래로 · Esc 닫기",BL_X1,566,false,10,FC_DIM,2,false);}
 else{const auto*L=blSel>=0&&blSel<int(blLines.size())?&blLines[size_t(blSel)]:nullptr;
  std::wstring hint;if(L){if(L->jump)hint=L"Enter · 두 번 누르기: 이 대사로 돌아가기";else if(L->src==1)hint=L"지도에 없는 줄이라 돌아갈 수 없습니다";else hint=blOrigin==2?L"불러오기 전의 기록이라 돌아갈 수 없습니다":L"오래된 기록이라 돌아갈 수 없습니다";if(!L->voice.empty())hint+=L"   Space · 스피커: 음성";}
  D2DText(hint,BL_X0+6,566,false,10.5f,FC_DIM,0,false);}}
static std::vector<float> blFrameMs;
static void BlFrame(double ms){if(perf&&blFrameMs.size()<50000)blFrameMs.push_back(float(ms));}

// ------------------------------------------------------------------------------------------------ 찾기
static void BlShowSearch(bool on){blSearchOn=on;if(!fcSearch){BlRedraw();return;}
 if(on){RECT b=PR(BL_X0+40,558.5f,BL_X0+300,573.5f);MoveWindow(fcSearch,b.left,b.top,b.right-b.left,b.bottom-b.top,TRUE);SendMessageW(fcSearch,WM_SETFONT,(WPARAM)FCFont(false,10.5f),TRUE);ShowWindow(fcSearch,SW_SHOW);SetFocus(fcSearch);}
 else{ShowWindow(fcSearch,SW_HIDE);SetFocus(fcWindow);}BlRedraw();}
static void BlSearchUpdate(){wchar_t q[256]{};if(fcSearch)GetWindowTextW(fcSearch,q,256);std::wstring ql;for(wchar_t*c=q;*c;c++)ql+=(wchar_t)towlower(*c);blQuery=ql;blHits.clear();blHitAt=-1;
 if(!blQuery.empty())for(int i=0;i<int(blLines.size());i++)if(blLines[size_t(i)].search.find(blQuery)!=std::wstring::npos)blHits.push_back(i);
 if(!blHits.empty()){int k=-1;for(int t=int(blHits.size())-1;t>=0;t--)if(blHits[size_t(t)]<=blSel){k=t;break;}if(k<0)k=int(blHits.size())-1;blHitAt=k;blSel=blHits[size_t(k)];BlEnsureVisible(blSel);}
 BlLog("search len=%d hits=%d at=%d sel=%d",int(blQuery.size()),int(blHits.size()),blHitAt,blSel);BlRedraw();}
static void BlSearchStep(int dir){if(blHits.empty()){FCSound("cancel");BlLog("search_step dir=%d at=-1 sel=%d hits=0",dir,blSel);return;}int n=int(blHits.size());blHitAt=((blHitAt<0?n:blHitAt)+(dir<0?-1:1)+n)%n;BlSelect(blHits[size_t(blHitAt)]);
 BlLog("search_step dir=%d at=%d sel=%d",dir,blHitAt,blSel);}

// ------------------------------------------------------------------------------------------------ 열기·닫기·이동
static void BlClose(const char*why){if(!blOpen)return;blCloseWhy=why;if(strcmp(why,"jump"))FCSound("cancel");blOpen=false;}
static void BlFallback(const char*why){BlLog("fallback why=%s",why);ConsoleChoose(6,true);}
static bool BlCanOpen(){return BlOn()&&!fcOpen&&!blOpen&&!fcLoading&&!fcCover&&FCLoad()&&FCD2DEnsureFactories();}
static bool BlRequest(int via){if(!BlCanOpen())return false;if(!blQueued)blQueued=PostMessageW(Game(),WM_BLOPEN,WPARAM(via),0)!=FALSE;BlLog("request via=%d queued=%d",via,int(blQueued));return blQueued;}
// VarWrite(ReconquistaHD.cpp): 「기록」 단추($click: @is_select 1 → @ret 6)·휠 위($mroll: @is_select 2 → @ret 6) — @ret 6 을 쓰는 때
static bool BlRetPressed(const Variable*v){if(!v||v->hash!=0xcaceeb7fu||v->value!=6||!BlOn())return false;Variable*sel=VarOf(0x405ba90fu);if(!sel)return false;int via=sel->value==2?3:2;if(!BlRequest(via))return false;sel->value=0;return true;}
// VarWrite: 선택지 대기의 휠 위(menu.mjo 의 처리기가 $1ceab3b0 에 3 → 고리를 나와 history) — 0 으로 바꿔 대기를 잇는다
static bool BlChoiceWheel(Variable*v){if(!v||v->hash!=0x1ceab3b0u||v->value!=3||!BlOn())return false;if(!BlRequest(4))return false;v->value=0;return true;}
// ConsoleKey(ReconquistaHD.cpp): PgUp(consoleKeys 의 {VK_PRIOR,6}), 글 대기·선택지 대기(@is_select 0)일 때
static bool BlKeyOpen(){if(!BlOn())return false;Variable*sel=VarOf(0x405ba90fu);if(!sel||sel->value!=0||GetTickCount64()-blSelTick>500)return false;return BlRequest(1);}
static void BlJump(){if(blSel<0||blSel>=int(blLines.size()))return;const BlLine L=blLines[size_t(blSel)];int order=L.node>=0?fcNodes[L.node].order:-1;
 BlLog("jump_ask idx=%d order=%d jump=%d kind=%d",blSel,order,int(L.jump),L.kind);
 if(!L.jump||L.node<0){FCSound("cancel");return;}
 if(fcLoading||fcOpen)return;
 BlVoiceStop("jump");
 if(!BacklogAsk()){BlLog("jump no");SetFocus(blSearchOn&&fcSearch?fcSearch:fcWindow);BlRedraw();return;}
 if(!FCPrepare(L.node,false,false)){FCSound("cancel");BlLog("jump prepare_failed order=%d",order);BlRedraw();return;}
 if(fcReplay){fcReplay=false;fcReplayStage=0;fcProtected=false;FCLog("backlog leaves replay: savedata own");if(fcTitleBefore[0])GameTitle(fcTitleBefore);fcTitleBefore[0]=0;}
 FCSound("push");BlClose("jump");fcOverScene=true;FCCover(true,L"그 대사로 가는 중…");BlLog("jump go order=%d",order);}
static void BlWheel(float notches,bool mayClose){if(notches<0&&mayClose&&blTarget>=BlMaxScroll()-0.5f){BlClose("wheel");return;}BlScrollTo(blTarget-notches*3.f*(blLine1+2*BL_PAD));}
static void BlMoveSel(int d){if(blLines.empty())return;BlSelect((blSel<0?int(blLines.size()):blSel)+d);}
static LRESULT BlProc(HWND h,UINT m,WPARAM w,LPARAM l){int x=(short)LOWORD(l),y=(short)HIWORD(l);
 switch(m){
 case WM_ERASEBKGND:return 1;
 case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(h,&ps);FCRender(h,nullptr,false);EndPaint(h,&ps);return 0;}
 case WM_PRINT:case WM_PRINTCLIENT:FCRender(h,(HDC)w,l!=0);return 0;
 case WM_SIZE:FCLayout();if(fcHrt){RECT cr{};GetClientRect(h,&cr);if(cr.right>0&&cr.bottom>0){fcHrt->Resize(D2D1::SizeU(UINT32(cr.right),UINT32(cr.bottom)));fcHrtW=cr.right;fcHrtH=cr.bottom;}}if(blSearchOn)BlShowSearch(true);return 0;
 case WM_CTLCOLOREDIT:{static HBRUSH b=CreateSolidBrush(RGB(6,6,10));SetTextColor((HDC)w,FC_WHITE);SetBkColor((HDC)w,RGB(6,6,10));return (LRESULT)b;}
 case WM_COMMAND:if(HIWORD(w)==EN_CHANGE&&reinterpret_cast<HWND>(l)==fcSearch)BlSearchUpdate();return 0;
 case WM_TIMER:
  if(w==BL_ANIM_TIMER){double dt=Ms(blAnimT);blAnimT=Now();float k=1.f-expf(-float(dt)/55.f);blScroll+=(blTarget-blScroll)*k;if(fabsf(blTarget-blScroll)<0.25f){blScroll=blTarget;blAnim=false;KillTimer(h,BL_ANIM_TIMER);}BlRedraw();return 0;}
  if(w==BL_TEST_TIMER){if(blTestLeft<=0){KillTimer(h,BL_TEST_TIMER);BlLog("scrolltest done frames=%d",int(blFrameMs.size()));return 0;}blTestLeft--;if(++blTestStep%12==0)blTestDir=-blTestDir;BlWheel(-float(blTestDir),false);return 0;}
  return 0;
 }
 if(fcAsk)return (FCInputMessage(m)&&m!=WM_TIMER)?0:DefWindowProcW(h,m,w,l);   // 묻는 동안은 BacklogAsk 의 고리가 받는다
 switch(m){
 case WM_KEYDOWN:{bool ctrl=GetKeyState(VK_CONTROL)<0,shift=GetKeyState(VK_SHIFT)<0;
  switch(w){case VK_ESCAPE:if(blSearchOn)BlShowSearch(false);else BlClose("esc");return 0;
   case VK_UP:BlMoveSel(-1);return 0;case VK_DOWN:BlMoveSel(1);return 0;
   case VK_PRIOR:BlMoveSel(-BlPageLines());return 0;case VK_NEXT:BlMoveSel(BlPageLines());return 0;
   case VK_HOME:BlSelect(0);return 0;case VK_END:BlSelect(int(blLines.size())-1);return 0;
   case VK_RETURN:if(!(l&(1L<<30)))BlJump();return 0;
   case VK_SPACE:if(!(l&(1L<<30)))BlVoicePlay(blSel);return 0;
   case VK_F3:BlSearchStep(shift?1:-1);return 0;
   case 'F':if(ctrl)BlShowSearch(true);return 0;}
  return 0;}
 case WM_MOUSEWHEEL:{float notches=float(GET_WHEEL_DELTA_WPARAM(w))/float(WHEEL_DELTA);BlWheel(notches,true);return 0;}
 case WM_MOUSEMOVE:{TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,h,0};TrackMouseEvent(&t);float lx=LX(x),ly=LY(y);
  if(blDrag){float vh=BlViewH(),th=std::max(24.f,vh*vh/std::max(1.f,blContentH));float frac=(ly-blDragOff-BL_Y0)/std::max(1.f,vh-th);BlScrollTo(frac*BlMaxScroll(),false);return 0;}
  int hot=lx>=BL_X0&&lx<BL_X1?BlLineAt(ly):-1;if(hot!=blHot){blHot=hot;BlRedraw();}return 0;}
 case WM_MOUSELEAVE:if(blHot!=-1){blHot=-1;BlRedraw();}return 0;
 case WM_LBUTTONDOWN:{float lx=LX(x),ly=LY(y);SetFocus(h);
  if(lx>=BL_BAR_X-3&&lx<BL_BAR_X+8&&ly>=BL_Y0&&ly<BL_Y1&&blContentH>BlViewH()){float vh=BlViewH(),th=std::max(24.f,vh*vh/blContentH),tt=BL_Y0+(vh-th)*(blScroll/std::max(1.f,BlMaxScroll()));
   if(ly>=tt&&ly<tt+th){blDrag=true;blDragOff=ly-tt;SetCapture(h);}else BlScrollTo(blTarget+(ly<tt?-1.f:1.f)*vh*0.9f);BlRedraw();return 0;}
  int i=lx>=BL_X0&&lx<BL_X1?BlLineAt(ly):-1;if(i<0)return 0;
  if(lx>=BL_ICON_X-9&&lx<BL_ICON_X+9&&!blLines[size_t(i)].voice.empty()){blSel=i;BlVoicePlay(i);return 0;}
  BlSelect(i,false);return 0;}
 case WM_LBUTTONUP:if(blDrag){blDrag=false;ReleaseCapture();BlRedraw();}return 0;
 case WM_LBUTTONDBLCLK:{float lx=LX(x),ly=LY(y);int i=lx>=BL_X0&&lx<BL_ICON_X-9?BlLineAt(ly):-1;if(i>=0){blSel=i;BlJump();}return 0;}
 case WM_RBUTTONUP:BlClose("right");return 0;
 case WM_CLOSE:BlClose("close");return 0;}
 return DefWindowProcW(h,m,w,l);}
// WM_APP+88(Layout 훅): 모달 루프(지도와 같게: 게임 스레드, VM 은 대기 안). 배경은 그 순간의 장면을 어둡게.
static void BlOpen(int via){LONGLONG t0=Now();blQueued=false;if(!BlCanOpen()){BlLog("open refused via=%d fc_open=%d loading=%d cover=%d",via,int(fcOpen),int(fcLoading),int(fcCover));return;}game=Game();
 using EnableImeFn=BOOL(WINAPI*)(HWND,BOOL);auto enableIme=(EnableImeFn)GetProcAddress(GetModuleHandleW(L"user32.dll"),"WINNLSEnableIME");BOOL oldIme=enableIme?enableIme(game,TRUE):TRUE;
 FCEnsureWindow();if(!fcWindow){if(enableIme)enableIme(game,oldIme);BlFallback("window");return;}
 fcOverScene=false;RECT r{};GetClientRect(game,&r);MoveWindow(fcWindow,0,0,r.right,r.bottom,TRUE);FCLayout();
 if(!FCD2DEnsureTarget()){if(enableIme)enableIme(game,oldIme);BlFallback("d2d");return;}
 CaptureScene();BlBuild();blVia=via;blOpen=true;blCloseWhy="";blQuery.clear();blHits.clear();blHitAt=-1;blSearchOn=false;blHot=-1;blDrag=false;blAnim=false;fcComposing=false;
 if(fcSearch){SetWindowTextW(fcSearch,L"");ShowWindow(fcSearch,SW_HIDE);ImmAssociateContextEx(fcSearch,nullptr,IACE_DEFAULT);}
 blSel=int(blLines.size())-1;for(int i=int(blLines.size())-1;i>=0;i--)if(blLines[size_t(i)].jump){blSel=i;break;}
 blScroll=blTarget=BlMaxScroll();if(blSel>=0){BlEnsureVisible(blSel);blScroll=blTarget;}
 ShowWindow(fcWindow,SW_SHOW);SetWindowPos(fcWindow,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);SetFocus(fcWindow);
 if(via!=3&&via!=4)FCSound("push");   // 휠은 대본 처리기가 이미 push 를 냈다
 UpdateWindow(fcWindow);
 BlLog("open via=%d lines=%d jump=%d text=%d opts=%d voice=%d sel=%d order=%d ms=%.1f",via,int(blLines.size()),blStatJump,blStatText,blStatOpt,blStatVoice,blSel,blSel>=0&&blLines[size_t(blSel)].node>=0?fcNodes[blLines[size_t(blSel)].node].order:-1,Ms(t0));
 MSG msg{};bool quit=false;while(blOpen){BOOL got=GetMessageW(&msg,nullptr,0,0);if(got<=0){quit=got==0;break;}
  if(msg.hwnd==game&&(msg.message==WM_KEYDOWN||msg.message==WM_MOUSEWHEEL)){BlProc(fcWindow,msg.message,msg.wParam,msg.lParam);continue;}   // 초점이 게임 창에 있어도 기록의 키·휠
  if(msg.hwnd==game&&FCInputMessage(msg.message))continue;
  if(msg.hwnd==game&&msg.message==WM_CLOSE){blOpen=false;blCloseWhy="quit";PostMessageW(game,WM_CLOSE,0,0);break;}
  if(msg.message==WM_TIMER&&msg.hwnd!=fcWindow)continue;   // 엔진 타이머는 멈춘 채(지도와 같다)
  TranslateMessage(&msg);DispatchMessageW(&msg);}
 blOpen=false;KillTimer(fcWindow,BL_ANIM_TIMER);KillTimer(fcWindow,BL_TEST_TIMER);blAnim=false;blTestLeft=0;BlVoiceStop("close");
 if(blSearchOn&&fcSearch)ShowWindow(fcSearch,SW_HIDE);blSearchOn=false;fcComposing=false;if(enableIme)enableIme(game,oldIme);
 if(!fcCover)ShowWindow(fcWindow,SW_HIDE);if(blDrag){blDrag=false;}ReleaseCapture();FCDrainInput();SetFocus(game);InvalidateRect(game,nullptr,FALSE);
 if(!fcOverScene)FCFree(fcSceneShot);   // 점프 덮개는 장면 그림을 쓴다
 if(fcLoading)*(int*)0x49467c=1;
 blCloseTick=GetTickCount64();BlLog("close why=%s jump=%d",blCloseWhy,int(fcLoading));if(quit)PostQuitMessage((int)msg.wParam);}

// ------------------------------------------------------------------------------------------------ 시험(RECON_PERF): WM_APP+80 op 220~239, lParam = 인자
// 220 열기(들머리 5) · 221 목록 적기(열지 않았으면 짜기만) · 222 lp=order 그 줄 고르기(가장 새 것) · 223 고른 줄로 이동(Enter 와 같음)
// 224 고른 줄 음성 · 225 없는 음성 · 226 음성 멈춤 · 227 lp=k 찾기(RECON_BL_QUERIES 의 k번째, '|' 로 나눔) · 228 닫기
// 229 lp=n 휠 n번 흉내(프레임 시간 모음) · 230 프레임 통계 · 231 상태 · 232 lp=0 Enter(위로) 1 Shift+Enter(아래로) · 233 lp=k 줄 번호로 고르기
// 234 대기 상태(@is_select·$1ceab3b0·@ret, 고리가 마지막으로 읽은 뒤 ms) · 235 lp=n 선택지 대기에서 n번 고르기(menu.mjo 의 클릭 처리기처럼 $adf4fda3=n, $1ceab3b0=1)
// 236 lp=MAKELPARAM(x,y) 엔진이 읽는 커서를 논리 좌표 (x,y) 로(숨은 데스크톱 시험의 단추 누르기), lp=-1 끄기
static void BlListLog(){std::string s;int part=0;char b[24];
 auto flush=[&](){BlLog("list_part k=%d items=%s",part++,s.c_str());s.clear();};
 std::wstring all;for(size_t i=0;i<blLines.size();i++){const auto&L=blLines[i];if(L.jump){all+=L.speaker;all+=L'\x1f';all+=L.text;all+=L'\x1e';}if(L.kind==2)sprintf_s(b,"c%d",fcNodes[L.node].order);else if(L.jump)sprintf_s(b,"%d",fcNodes[L.node].order);else strcpy_s(b,L.src==1?"x":"o");if(!L.voice.empty())strcat_s(b,"v");if(!s.empty())s+=',';s+=b;if((i+1)%150==0)flush();}
 if(!s.empty())flush();using CrcFn=DWORD(WINAPI*)(DWORD,const void*,ULONG);static auto crc=(CrcFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlComputeCrc32");DWORD jc=crc?crc(0,all.data(),ULONG(all.size()*sizeof(wchar_t))):0;
 BlLog("list n=%d parts=%d open=%d sel=%d origin=%d log=%d jcrc=%08lx",int(blLines.size()),part,int(blOpen),blSel,blOrigin,blCount,(unsigned long)jc);}
static void BlTest(int op,LPARAM lp){
 if(op==220){if(!BlRequest(5))BlLog("test_open refused");return;}
 if(op==221){if(!blOpen)BlBuild();BlListLog();return;}
 if(op==222){int k=-1;for(int i=int(blLines.size())-1;i>=0;i--)if(blLines[size_t(i)].node>=0&&fcNodes[blLines[size_t(i)].node].order==int(lp)){k=i;break;}if(k>=0)BlSelect(k);BlLog("sel idx=%d order=%d ok=%d",k,int(lp),int(k>=0));return;}
 if(op==233){if(lp>=0&&lp<LPARAM(blLines.size()))BlSelect(int(lp));BlLog("sel idx=%d ok=%d",blSel,int(lp>=0&&lp<LPARAM(blLines.size())));return;}
 if(op==223){BlJump();return;}
 if(op==224){BlVoicePlay(blSel);return;}
 if(op==225){BlVoicePlay(blSel,"__bl_missing_voice__");return;}
 if(op==226){BlVoiceStop("test");return;}
 if(op==227){wchar_t all[2048]{};GetEnvironmentVariableW(L"RECON_BL_QUERIES",all,2048);std::wstring q;int k=0;for(wchar_t*c=all;;c++){if(*c==L'|'||!*c){if(k==int(lp))break;k++;q.clear();if(!*c)break;continue;}q+=*c;}
  if(!blOpen||!fcSearch){BlLog("search refused open=%d",int(blOpen));return;}if(!blSearchOn)BlShowSearch(true);SetWindowTextW(fcSearch,q.c_str());BlSearchUpdate();return;}
 if(op==228){BlClose("test");return;}
 if(op==229){if(!blOpen||!fcWindow)return;blFrameMs.clear();blTestLeft=int(lp>0?lp:60);blTestDir=-1;blTestStep=0;SetTimer(fcWindow,BL_TEST_TIMER,45,nullptr);BlLog("scrolltest start n=%d",blTestLeft);return;}
 if(op==230){std::vector<float> v=blFrameMs;std::sort(v.begin(),v.end());auto q=[&](double p){return v.empty()?0.f:v[std::min(v.size()-1,size_t(p*double(v.size()-1)+0.5))];};RECT cr{};if(fcWindow)GetClientRect(fcWindow,&cr);
  BlLog("frames n=%d p50=%.2f p95=%.2f max=%.2f size=%ldx%ld",int(v.size()),q(.5),q(.95),v.empty()?0.f:v.back(),cr.right,cr.bottom);return;}
 if(op==231){BlLog("state open=%d sel=%d scroll=%.1f target=%.1f max=%.1f lines=%d voice=%d playing=%d hits=%d at=%d search=%d",int(blOpen),blSel,blScroll,blTarget,BlMaxScroll(),int(blLines.size()),blVoiceHandle,int(BlVoicePlaying()),int(blHits.size()),blHitAt,int(blSearchOn));return;}
 if(op==232){BlSearchStep(lp?1:-1);return;}
 if(op==234){ULONGLONG t=GetTickCount64();Variable*sel=VarOf(0x405ba90fu),*ch=VarOf(0x1ceab3b0u),*ret=VarOf(0xcaceeb7fu);
  BlLog("wait sel=%d choice=%d ret=%d sel_ms=%llu choice_ms=%llu open=%d",sel?sel->value:-99,ch?ch->value:-99,ret?ret->value:-99,blSelTick?t-blSelTick:999999ull,blChoiceTick?t-blChoiceTick:999999ull,int(blOpen));return;}
 if(op==236){if(lp<0)testCursor=false;else{testCursor=true;testCursorX=int(short(LOWORD(lp)));testCursorY=int(short(HIWORD(lp)));}BlLog("test_cursor on=%d x=%d y=%d",int(testCursor),testCursorX,testCursorY);return;}
 if(op==235){Variable*ch=VarOf(0x1ceab3b0u),*pick=VarOf(0xadf4fda3u);bool ok=ch&&pick&&ch->value==0&&GetTickCount64()-blChoiceTick<500;if(ok){pick->value=int(lp);ch->value=1;}BlLog("pick n=%d ok=%d",int(lp),int(ok));return;}}
