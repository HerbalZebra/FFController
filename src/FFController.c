// FFController - native-feeling Xbox controller support for Freedom Fighters (PC re-release)
// Drop-in xinput9_1_0.dll. Nothing on disk in the game is modified.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef struct { WORD b; BYTE lt, rt; SHORT lx, ly, rx, ry; } PAD;
typedef struct { DWORD packet; PAD p; } XSTATE;
typedef DWORD (WINAPI *XGet)(DWORD, XSTATE*);
typedef DWORD (WINAPI *XSet)(DWORD, void*);
typedef DWORD (WINAPI *XCaps)(DWORD, DWORD, void*);
static XGet xget; static XSet xset; static XCaps xcaps;

enum { UP=1,DOWN=2,LEFT=4,RIGHT=8,START=0x10,BACK=0x20,L3=0x40,R3=0x80,LB=0x100,RB=0x200,A=0x1000,B=0x2000,X=0x4000,Y=0x8000,
       LT=0x10000, RT=0x20000, L3HOLD=0x40000, L3TAP=0x80000, SUP=0x100000,SDOWN=0x200000,SLEFT=0x400000,SRIGHT=0x800000 };

static char g_dir[MAX_PATH], g_ini[MAX_PATH], g_log[MAX_PATH];
static BYTE *g_exe; static DWORD g_exeSize;
static CRITICAL_SECTION g_cs; static PAD g_pad; static DWORD g_btn; static BOOL g_on; static BOOL g_known; static volatile LONG g_have; static int g_prompts;   // latest pad, valid+focused
static volatile LONG g_lastHook; static volatile LONG g_hooked;
static struct { float speedX,speedY,aimMul,scopeMul,curve,dzL,dzR; int invertY, trig, dropMs; float cursor; } C;

static void logf_(const char *f, ...) {
    FILE *h = fopen(g_log, "a"); if (!h) return;
    va_list a; va_start(a, f); vfprintf(h, f, a); va_end(a); fputc('\n', h); fclose(h);
}

// ---------------------------------------------------------------- keys
typedef struct { const char *n; WORD sc; } KEY;   // sc: scancode, 0xE000=extended, 0xF00x=mouse button
static const KEY keys[] = {
 {"ESC",1},{"1",2},{"2",3},{"3",4},{"4",5},{"5",6},{"6",7},{"7",8},{"8",9},{"9",10},{"0",11},{"TAB",15},
 {"Q",16},{"W",17},{"E",18},{"R",19},{"T",20},{"Y",21},{"U",22},{"I",23},{"O",24},{"P",25},{"ENTER",28},{"LCTRL",29},
 {"A",30},{"S",31},{"D",32},{"F",33},{"G",34},{"H",35},{"J",36},{"K",37},{"L",38},{"LSHIFT",42},{"Z",44},{"X",45},{"C",46},
 {"V",47},{"B",48},{"N",49},{"M",50},{"RSHIFT",54},{"LALT",56},{"SPACE",57},
 {"F1",59},{"F2",60},{"F3",61},{"F4",62},{"F5",63},{"F6",64},{"F7",65},{"F8",66},{"F9",67},{"F10",68},{"F11",87},{"F12",88},
 {"UP",0xE048},{"DOWN",0xE050},{"LEFT",0xE04B},{"RIGHT",0xE04D},{"MOUSE1",0xF001},{"MOUSE2",0xF002},{"MOUSE3",0xF003},{"NONE",0},{"SHOULDER",0xB000},
 // game actions, triggered directly so the keys chosen in the game's menu don't matter
 {"FIRE",0xA000},{"AIM",0xA001},{"JUMP",0xA002},{"USE",0xA003},{"CROUCH",0xA004},{"MELEE",0xA005},{"FOLLOW",0xA006},{"ATTACK",0xA007},{"DEFEND",0xA008},{"WALK",0xA009}};
// handle = where the hero object keeps the action's handle, field = where its result goes, tap = only on the press
static const struct { WORD handle, field; BYTE tap; WORD key; } acts[] = {
 {0x93,0x169,0,0xF001},{0x8F,0x16C,0,0xF002},{0xBF,0x175,1,57},{0x9B,0x16B,1,18},{0xC7,0x176,0,29},{0x9F,0x1B4,1,16},{0xB3,0x170,0,2},{0xAF,0x16F,0,3},{0xAB,0x16E,0,4},{0x8B,0x1A4,0,42} };
static WORD keyByName(const char *s) {
    for (int i=0;i<(int)(sizeof keys/sizeof*keys);i++) if(!_stricmp(s,keys[i].n)) return keys[i].sc;
    logf_("Unknown key name in ini: %s", s); return 0;
}
static volatile LONG g_swap; static volatile int g_left;                   // camera shoulder: when it was last switched, and 1 = the other one
static void sendKey(WORD k, BOOL down) {
    INPUT in; memset(&in,0,sizeof in);
    if (!k) return;
    if (k==0xB000) { if (down) InterlockedExchange(&g_swap,(LONG)(GetTickCount()|1)), g_left=!g_left; return; }
    if ((k&0xFF00)==0xA000) { k&=0xFF; if (g_known && k!=0) return; k=acts[k].key; }   // FIRE also clicks, for "press fire" prompts
    if ((k&0xFF00)==0xF000) {
        static const DWORD dn[]={0,MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_MIDDLEDOWN};
        in.type=INPUT_MOUSE; in.mi.dwFlags = down? dn[k&3] : dn[k&3]<<1;
    } else {
        in.type=INPUT_KEYBOARD; in.ki.wScan=k&0xFF;
        in.ki.dwFlags=KEYEVENTF_SCANCODE|((k&0xFF00)==0xE000?KEYEVENTF_EXTENDEDKEY:0)|(down?0:KEYEVENTF_KEYUP);
    }
    SendInput(1,&in,sizeof in);
}

typedef struct { DWORD btn; const char *name, *def; WORD key; } MAP;
static MAP game[] = { {A,"A","JUMP"},{X,"X","FOLLOW"},{Y,"Y","ATTACK"},{B,"B","DEFEND"},{RB,"RB","USE"},{LB,"LB","CROUCH"},{RT,"RT","FIRE"},
 {LT,"LT","AIM"},{R3,"R3","MELEE"},{L3TAP,"L3","SHOULDER"},{L3HOLD,"L3Hold","G"},{BACK,"Back","M"},{START,"Start","ESC"} };
static MAP menu[] = { {A,"A","ENTER"},{B,"B","ESC"},{X,"X","SPACE"},{RT,"RT","MOUSE1"},{BACK,"Back","M"},{START,"Start","ESC"},
 {UP|SUP,"Up","UP"},{DOWN|SDOWN,"Down","DOWN"},{LEFT|SLEFT,"Left","LEFT"},{RIGHT|SRIGHT,"Right","RIGHT"} };
#define N(a) ((int)(sizeof(a)/sizeof*(a)))

// Sent as well during play, in case a map or menu opens while the hero is still live. The game has no use for these keys otherwise.
static MAP also[] = { {A,"","",28},{UP,"","",0xE048},{DOWN,"","",0xE050},{LEFT,"","",0xE04B},{RIGHT,"","",0xE04D} };
// Held keys: one slot per mapping row (game rows, then menu rows, then extras).
static WORD g_held[N(game)+N(menu)+N(also)];
static void apply(MAP *m, int n, int base, DWORD btns) {
    for (int i=0;i<n;i++) {
        BOOL want = (btns & m[i].btn)!=0 && m[i].key;
        if (want && !g_held[base+i]) { g_held[base+i]=m[i].key; sendKey(m[i].key,TRUE); }
        else if (!want && g_held[base+i]) { sendKey(g_held[base+i],FALSE); g_held[base+i]=0; }
    }
}
static void releaseAll(void){ apply(game,N(game),0,0); apply(menu,N(menu),N(game),0); apply(also,N(also),N(game)+N(menu),0); }

// ---------------------------------------------------------------- config
static float ini_f(const char*s,const char*k,float d,float lo,float hi){ char b[64],t[32]; snprintf(t,sizeof t,"%g",d);
    GetPrivateProfileStringA(s,k,t,b,sizeof b,g_ini); float v=(float)atof(b); return v<lo?lo:v>hi?hi:v; }
static void loadMap(const char*sec, MAP*m,int n){ char b[64]; for(int i=0;i<n;i++){ GetPrivateProfileStringA(sec,m[i].name,m[i].def,b,sizeof b,g_ini); m[i].key=keyByName(b);} }
static void loadCfg(void) {
    C.speedX=ini_f("Aiming","TurnSpeed",160,10,1000);   C.speedY=ini_f("Aiming","LookUpDownSpeed",95,10,1000);
    C.aimMul=ini_f("Aiming","PrecisionAimMultiplier",0.5f,0.05f,2); C.scopeMul=ini_f("Aiming","ScopeMultiplier",0.5f,0.05f,2);
    C.curve=ini_f("Aiming","Curve",1.8f,1,4);           C.invertY=(int)ini_f("Aiming","InvertY",0,0,1);
    C.dzL=ini_f("Sticks","LeftDeadzone",0.22f,0,0.9f);  C.dzR=ini_f("Sticks","RightDeadzone",0.16f,0,0.9f);
    C.trig=(int)ini_f("Sticks","TriggerThreshold",40,1,254);
    C.dropMs=(int)ini_f("Sticks","L3HoldMs",450,50,3000);
    C.cursor=ini_f("Menus","CursorSpeed",1100,50,8000);
    g_prompts=GetPrivateProfileIntA("Display","XboxPrompts",1,g_ini);
    loadMap("GameButtons",game,N(game)); loadMap("MenuButtons",menu,N(menu));
}

// ---------------------------------------------------------------- sticks
// Radial deadzone, rescaled to 0..1. Returns magnitude, writes unit direction.
static float stick(SHORT sx, SHORT sy, float dz, float *ux, float *uy) {
    float x=sx/32767.f, y=sy/32767.f, m=sqrtf(x*x+y*y);
    *ux=*uy=0; if (m<=dz || m<=0.0001f) return 0;
    *ux=x/m; *uy=y/m; m=(m-dz)/(0.97f-dz); return m>1?1:m;
}

// ---------------------------------------------------------------- game hook
// Field offsets inside the hero input object (packed, so always go through memcpy for wide types).
#define U8(o)  (((volatile BYTE*)self)[o])
static float rdf(BYTE*p,int o){float f;memcpy(&f,p+o,4);return f;} static void wrf(BYTE*p,int o,float f){memcpy(p+o,&f,4);}
static DWORD rdd(BYTE*p,int o){DWORD d;memcpy(&d,p+o,4);return d;}
enum { F_MODE=0x4D, F_INVY=0x55, F_INVX=0x56, F_HERO=0x5F, F_WHEEL=0x168, F_FWD=0x171, F_BACK=0x172, F_LEFT=0x173, F_RIGHT=0x174,
       F_ZOOMIN=0x17F, F_ZOOMOUT=0x180, F_LOOKX=0x18B, F_LOOKY=0x18F, F_WHEELOPEN=0x1BC, F_NOMOVE1=0x1B5, F_NOMOVE2=0x1B7 };
typedef void (__attribute__((thiscall)) *HeroFn)(BYTE*);
static HeroFn g_orig;

static void tagWeapon(BYTE *hero);
static void maxb(BYTE*self,int o,int v){ if (v>U8(o)) U8(o)=(BYTE)v; }

// Same conditions the game checks before it lets an action through (cutscenes, locked controls...)
static BOOL allowedH(BYTE *h) {
    BYTE *sys=*(BYTE**)(g_exe+0x30039C); if (!h||!sys) return FALSE;
    BYTE *mgr=(BYTE*)(UINT_PTR)rdd(sys,0x1907); if (!mgr||rdd(mgr,0x120C)) return FALSE;
    if (rdd(h,0)) return TRUE;
    return h[0xC] && !(h[0x2E]&4) && !(h[0x42]&1) && (!sys[0x1B3E] || (h[0x2E]&8));
}
static BOOL allowed(BYTE *self, int off) { return allowedH((BYTE*)(UINT_PTR)rdd(self,off)); }

// USE goes through the game's own action system, because the briefing map and the weapon pick-up box ask for it themselves.
static volatile LONG g_useAt; static BOOL g_useNow; static BOOL g_useHook;
typedef BYTE (__attribute__((thiscall)) *ActFn)(void*, BYTE*, DWORD); static ActFn g_act;
typedef void (__attribute__((thiscall)) *UpdFn)(void*); static UpdFn g_upd;
static BYTE __attribute__((fastcall)) isActive(void *mgr, void *edx, BYTE *h, DWORD who) {
    (void)edx; if (!who) who=(DWORD)(UINT_PTR)__builtin_return_address(0);
    BYTE r=g_act(mgr,h,who);
    if (!r && g_useNow && h && !rdd(h,0)) { const char *n=(const char*)(UINT_PTR)rdd(h,4); if (n && !strcmp(n,"TapUse") && allowedH(h)) r=1; }
    return r;
}
static void __attribute__((fastcall)) inputUpdate(void *in, void *edx) {      // once per game frame, before anything reads input
    (void)edx; g_upd(in);
    DWORD t=(DWORD)InterlockedExchange(&g_useAt,0); g_useNow = t && (int)(GetTickCount()-t)<300;   // one press = one frame
}
static BOOL swapSlot(DWORD slot, DWORD expect, void *fn) {
    void **p=(void**)(g_exe+slot); DWORD o; if (*p!=(void*)(g_exe+expect) || !VirtualProtect(p,4,PAGE_READWRITE,&o)) return FALSE;
    *p=fn; VirtualProtect(p,4,o,&o); return TRUE;
}
static void hookUse(void) {
    g_act=(ActFn)(g_exe+0x37A00); g_upd=(UpdFn)(g_exe+0x2A430);
    g_useHook = swapSlot(0x27A70C,0x37A00,(void*)isActive) && swapSlot(0x278D48,0x2A430,(void*)inputUpdate);
    logf_("Use action hook: %d",g_useHook);
}
static void buttons(BYTE *self, DWORD b) {
    static DWORD prev; DWORD edge=b&~prev; prev=b;
    for (int i=0;i<N(game);i++) {
        if ((game[i].key&0xFF00)!=0xA000 || !(b&game[i].btn)) continue;
        int a=game[i].key&0xFF; BOOL hit=(edge&game[i].btn)!=0;
        if (a==3 && g_useHook) continue;
        if ((a==0||a==1||a==3) && U8(0x4C)) continue;                    // game ignores these here too
        if (!allowed(self,acts[a].handle)) continue;
        if (!acts[a].tap || hit) U8(acts[a].field)=0x7F;
        if (a==0 && hit) U8(0x16A)=0x7F;                                 // TapFire
    }
}
// The game's own unfinished pad driver maps X/Y/LT/RT to the weapon wheel. Make sure it has no devices at all.
static void killOwnPads(void) {
    BYTE *in=*(BYTE**)(g_exe+0x3003A0); static BOOL told;
    if (in && rdd(in,0x60)) { if(!told){ told=TRUE; logf_("Game had found %lu pad(s) itself; removed",rdd(in,0x60)); } DWORD z=0; memcpy(in+0x60,&z,4); }
}

static void __attribute__((fastcall)) heroInput(BYTE *self, void *edx) {
    (void)edx;
    static LARGE_INTEGER fq, last; LARGE_INTEGER now; static int zoomT;
    BYTE lock1 = U8(F_NOMOVE1);
    if (g_known) { killOwnPads(); tagWeapon((BYTE*)(UINT_PTR)rdd(self,F_HERO)); }
    g_orig(self);
    QueryPerformanceCounter(&now); if(!fq.QuadPart) QueryPerformanceFrequency(&fq);
    float dt=(float)((double)(now.QuadPart-last.QuadPart)/(double)fq.QuadPart); last=now;
    dt = dt<0 ? 0 : dt>0.05f ? 0.05f : dt;
    InterlockedExchange(&g_lastHook,(LONG)GetTickCount());

    PAD p; BOOL on; DWORD btn; EnterCriticalSection(&g_cs); p=g_pad; btn=g_btn; on=g_on; LeaveCriticalSection(&g_cs);
    if (!on) btn=0;
    if (g_known) buttons(self,btn);
    if (!on) return;

    BOOL scope = rdd(self,F_MODE)==3, wheelOpen = U8(F_WHEELOPEN)!=0;
    float sx = U8(F_INVX)? -1.f:1.f, sy = U8(F_INVY)? -1.f:1.f;     // follow the game's own invert options
    float ux,uy,m;

    // D-pad: zoom in the sniper scope, otherwise the weapon wheel exactly like the console pad
    int dx=((p.b&RIGHT)!=0)-((p.b&LEFT)!=0), dy=((p.b&DOWN)!=0)-((p.b&UP)!=0);
    if (scope) {
        int t=(int)GetTickCount();
        if (dy && t-zoomT>90) { zoomT=t; U8(dy<0?F_ZOOMIN:F_ZOOMOUT)=0x7F; }
    } else if (dx||dy) {
        BYTE *hero=(BYTE*)(UINT_PTR)rdd(self,F_HERO);
        if (hero && !rdd(hero,0x836) && !rdd(hero,0x832)) U8(F_WHEEL)=0x7F;
    }

    if (wheelOpen) {
        // While the wheel is up the game turns look movement into a wheel direction.
        m=stick(p.rx,p.ry,0.4f,&ux,&uy); float wx=0,wy=0;
        if (dx||dy) { wx=(float)dx; wy=(float)dy; } else if (m>0) { wx=ux; wy=-uy; }
        if (wx||wy) { wrf(self,F_LOOKX,wx*sx); wrf(self,F_LOOKY,wy*sy); }
        return;
    }

    // Left stick: true analogue movement, 0..127 per direction (31 = walk, 127 = run)
    m=stick(p.lx,p.ly,C.dzL,&ux,&uy);
    if (m>0 && !U8(F_WHEEL)) {
        if (lock1) { U8(F_NOMOVE1)=lock1; memset(self+F_FWD,0,4); }
        else if (!U8(F_NOMOVE2)) {
            float a=28.f+99.f*m; int f=(int)(uy*a), r=(int)(ux*a);
            if (f>0) maxb(self,F_FWD,f); else if (f<0) maxb(self,F_BACK,-f);
            if (r>0) maxb(self,F_RIGHT,r); else if (r<0) maxb(self,F_LEFT,-r);
        }
    }

    // Right stick: turn rate in degrees per second, independent of frame rate and mouse settings
    m=stick(p.rx,p.ry,C.dzR,&ux,&uy);
    if (m>0) {
        float k=powf(m,C.curve)*dt*0.01745329f;
        if (scope) k*=C.scopeMul; else if (p.lt>C.trig) k*=C.aimMul;
        wrf(self,F_LOOKX, rdf(self,F_LOOKX)+ux*k*C.speedX*sx);
        wrf(self,F_LOOKY, rdf(self,F_LOOKY)-uy*k*C.speedY*sy*(C.invertY?-1.f:1.f));
    }
}

// ---------------------------------------------------------------- on-screen prompts
// Game text holds markers such as "press $TapUse$"; swap them for pad names before the game fills in keyboard keys.
static const char *padName(MAP *m, int n, WORD key) {
    static const struct { DWORD b; const char *n; } L[]={{A,"A"},{B,"B"},{X,"X"},{Y,"Y"},{LB,"LB"},{RB,"RB"},{LT,"LT"},{RT,"RT"},{L3HOLD,"Hold LS"},{R3,"RS Click"},{BACK,"View"},{START,"Menu"}};
    for (int i=0;i<n;i++) if (m[i].key==key) for (int j=0;j<N(L);j++) if (m[i].btn==L[j].b) return L[j].n;
    return NULL;
}
static const char *labelFor(const char *t) {
    static const struct { const char *t; WORD key; BYTE menu; const char *fix; } T[]={
     {"TapFire",0xA000,0,0},{"HoldFire",0xA000,0,0},{"HoldPrecisionAim",0xA001,0,0},{"TapJump",0xA002,0,0},{"HoldJump",0xA002,0,0},{"TapUse",0xA003,0,0},
     {"HoldCrouch",0xA004,0,0},{"TapCloseCombat",0xA005,0,0},{"HoldFormFormation",0xA006,0,0},{"HoldAttack",0xA007,0,0},{"HoldDefend",0xA008,0,0},{"WalkModifier",0xA009,0,0},
     {"TapDropItem",34,0,0},{"TapActivateMap",50,0,0},{"TapActivateMenu",1,0,0},
     {"ZW_SELECT",28,1,0},{"ZW_APPLY_CHANGES",28,1,0},{"ZW_CANCEL",1,1,0},{"STARTGAME",57,1,0},{"START",0,0,"Menu"},
     {"HoldMoveForward1",0,0,"Left Stick"},{"HoldMoveBackward1",0,0,"Left Stick"},{"HoldMoveLeft1",0,0,"Left Stick"},{"HoldMoveRight1",0,0,"Left Stick"},
     {"HoldInventoryWheelMode",0,0,"D-Pad"},{"PC_TapMWheelUp",0,0,"D-Pad"},{"PC_TapMWheelDown",0,0,"D-Pad"},
     {"DIRLEFTRIGHT",0,0,"D-Pad"},{"DIRECTIONAL",0,0,"D-Pad"},{"DIRECTINAL",0,0,"D-Pad"} };
    for (int i=0;i<N(T);i++) if (!strcmp(t,T[i].t)) return T[i].fix? T[i].fix : T[i].menu? padName(menu,N(menu),T[i].key) : padName(game,N(game),T[i].key);
    return NULL;
}
static BOOL joiner(const char *a, int n) { static const char*J[]={", "," and "," or "," / "," "}; for(int i=0;i<N(J);i++) if((int)strlen(J[i])==n&&!memcmp(a,J[i],n)) return TRUE; return FALSE; }
// Returns FALSE if the text should be left to the game.
static BOOL padText(const char *in, char *out, int cap) {
    int o=0, end=-1; const char *last=NULL; BOOL any=FALSE;              // end = where the previous label finished in out
    while (*in) {
        const char *e; char tok[32]; const char *l=NULL;
        if (*in=='$' && (e=strchr(in+1,'$')) && e-in-1<(int)sizeof tok) { memcpy(tok,in+1,e-in-1); tok[e-in-1]=0; l=labelFor(tok); }
        else e=NULL;
        if (l) {
            any=TRUE; in=e+1;
            if (last && !strcmp(last,l) && joiner(out+end,o-end)) { o=end; continue; }  // "[X], [X] and [X]" -> "[X]"
            int n=(int)strlen(l); if (o+n+3>cap) return FALSE;
            out[o++]='['; memcpy(out+o,l,n); o+=n; out[o++]=']'; last=l; end=o;
        } else {
            int n = e? (int)(e+1-in) : 1; if (o+n+1>cap) return FALSE;                   // unknown marker: keep it whole
            memcpy(out+o,in,n); o+=n; in+=n;
        }
    }
    out[o]=0; return any;
}
typedef void (__attribute__((thiscall)) *TextFn)(void*, const char*);
static TextFn g_text[2];
static void setText(int w, void *self, const char *t) {
    char buf[1000]; if (t && g_prompts && g_have && padText(t,buf,sizeof buf)) t=buf;
    g_text[w](self,t);
}
static void __attribute__((fastcall)) setText0(void *self, void *edx, const char *t) { (void)edx; setText(0,self,t); }
static void __attribute__((fastcall)) setText1(void *self, void *edx, const char *t) { (void)edx; setText(1,self,t); }
static void hookPrompts(void) {
    static const struct { DWORD at, to; BYTE op; } P[]={{0x1AC5A0,0x1ABD90,0xE9},{0x1AC6E4,0x1ABD90,0xE8},{0x1AC59A,0x1ABB50,0xE9},{0x1AC6CD,0x1ABB50,0xE8}};
    for (int i=0;i<N(P);i++) { BYTE*p=g_exe+P[i].at; if (p[0]!=P[i].op || p+5+*(INT32*)(p+1)!=g_exe+P[i].to) { logf_("Prompt hook %d does not match; keyboard prompts stay",i); return; } }
    g_text[0]=(TextFn)(g_exe+0x1ABD90); g_text[1]=(TextFn)(g_exe+0x1ABB50);
    for (int i=0;i<N(P);i++) { BYTE*p=g_exe+P[i].at; DWORD o; if(!VirtualProtect(p,5,PAGE_EXECUTE_READWRITE,&o)) continue;
        *(INT32*)(p+1)=(INT32)((i<2?(BYTE*)setText0:(BYTE*)setText1)-(p+5)); VirtualProtect(p,5,o,&o); FlushInstructionCache(GetCurrentProcess(),p,5); }
    logf_("Xbox prompts ready");
}

// ---------------------------------------------------------------- weapon spread
// Every shot's cone is weapon accuracy (+0xCD: 1, or 0.5 in precision aim) x the weapon type's spread. The game only writes
// those two values for the player's weapon, so they are tagged in the lowest bit and the cone is scaled for tagged weapons only.
static float g_spread=1; static BOOL g_noRecoil;
static BYTE *g_heroGun, *g_hero; static int g_heroTeam=-1; static float g_foeSpread=1, g_hurt=1;
static BOOL isFoe(BYTE *who) {                                             // a soldier on another side, the same test the game uses for friendly fire
    typedef BYTE (__attribute__((thiscall)) *Is)(void*, DWORD);
    return who && who!=g_hero && g_heroTeam>=0 && ((Is)(*(void***)who)[0x1E0/4])(who,0x200006) && *(BYTE**)(who+0x54) && (int)rdd(*(BYTE**)(who+0x54),4)!=g_heroTeam;
}
static float __attribute__((fastcall)) spreadFor(void *type, void *edx, BYTE *weapon) {
    (void)edx; typedef float (__attribute__((thiscall)) *Get)(void*); typedef BYTE* (__attribute__((thiscall)) *Own)(void*);
    float s=((Get)(*(void***)type)[0x350/4])(type); DWORD a=rdd(weapon,0xCD);
    // The mark stays on a gun after it is dropped, so it only counts while the player is the one holding it.
    if ((a==0x3F000001u || a==0x3F800001u) && weapon==g_heroGun) return s*g_spread;
    if (g_foeSpread!=1 && isFoe(((Own)(*(void***)weapon)[0x2F4/4])(weapon))) return s*g_foeSpread;
    return s;
}
static void tagWeapon(BYTE *hero) {                                        // keeps the first shot after a weapon change right too
    typedef BYTE* (__attribute__((thiscall)) *Get)(void*); g_hero=hero; g_heroGun=NULL; if (!hero) return;
    g_heroTeam = *(BYTE**)(hero+0x54)? (int)rdd(*(BYTE**)(hero+0x54),4) : -1;
    BYTE *w=((Get)(*(void***)hero)[0x50C/4])(hero); if (!(g_heroGun=w) || g_spread==1) return;
    DWORD a=rdd(w,0xCD); if (a==0x3F000000u || a==0x3F800000u) { a|=1; memcpy(w+0xCD,&a,4); }
}
// Health lost by the player to bullets, and to melee and explosions. Falls, medkits and everybody else are left alone.
static float __attribute__((fastcall)) hurtHero(BYTE *hero, void *edx, float change, DWORD by, DWORD how) {
    (void)edx; typedef float (__attribute__((thiscall)) *Fn)(BYTE*, float, DWORD, DWORD);
    return ((Fn)(g_exe+0x18B690))(hero, change<0? change*g_hurt : change, by, how);
}
// Damage the player does: every hit on a soldier (bullet, melee, blast) arrives here with who did it and how much.
static float g_hit=1; typedef void (__attribute__((thiscall)) *HitFn)(BYTE*, BYTE*); static HitFn g_takeHit; static int g_hits;
static void __attribute__((fastcall)) takeHit(BYTE *who, void *edx, BYTE *hit) {
    (void)edx; typedef BYTE* (__attribute__((thiscall)) *GetFn)(void*, DWORD); BYTE *world=*(BYTE**)(*(BYTE**)(g_exe+0x30039C)+0x9B); float was=rdf(hit,0x28);
    BOOL mine = world && g_hero && rdd(hit,0) && (*(GetFn**)world)[0x58/4](world,rdd(hit,0))==g_hero && isFoe(who);
    if (mine) { wrf(hit,0x28,was*g_hit); if (!g_hits++) logf_("First hit: %.0f -> %.0f",was,was*g_hit); }
    g_takeHit(who,hit);
    if (mine) wrf(hit,0x28,was);                                           // a blast passes the same note to everybody it reaches
}
static BOOL swapSlot(DWORD slot, DWORD expect, void *fn);
static BOOL poke(DWORD at, const BYTE *old, const BYTE *new_, int n) {
    BYTE *p=g_exe+at; DWORD o; if (memcmp(p,old,n) || !VirtualProtect(p,n,PAGE_EXECUTE_READWRITE,&o)) return FALSE;
    memcpy(p,new_,n); VirtualProtect(p,n,o,&o); FlushInstructionCache(GetCurrentProcess(),p,n); return TRUE;
}
// ---------------------------------------------------------------- over-the-shoulder camera
// The follow camera already has a sideways/upward offset which the game only uses while aiming (20 right); the rest of the time it
// is 0. Fill it in. It is tied to the distance so walls, which pull the camera in, also bring it back behind the player. Bullets are
// aimed from wherever the camera really is, so they still go to the crosshair.
typedef void (__attribute__((thiscall)) *CamFn)(BYTE*); static CamFn g_camMove; static float g_side,g_up,g_dist;
// How far there is open space beside the player, up to max. Same ray test, with the player himself ignored, that the game uses behind him.
static float sideRoom(BYTE *cam, float max, float sign) {
    typedef BYTE* (__attribute__((thiscall)) *GetFn)(void*, DWORD); typedef void (__attribute__((thiscall)) *FlagFn)(void*, DWORD, DWORD);
    typedef BYTE (__attribute__((thiscall)) *RayFn)(void*, void*, int, int, int, int, int);
    BYTE *world=*(BYTE**)(*(BYTE**)(g_exe+0x30039C)+0x9B), *hero, *scene, *body, ray[0x100]; FlagFn flag=(FlagFn)(g_exe+0xDC320); float len=max+20, d=0;
    if (!world || !(scene=*(BYTE**)(world+0xADC)) || !(hero=(*(GetFn**)world)[0x58/4](world,rdd(cam,0x368))) || !(body=*(BYTE**)(hero+8))) return max;
    memset(ray,0,sizeof ray); memcpy(ray,cam+0x274,0x82); memcpy(ray,cam+0x30C,12);
    for (int i=0;i<3;i++) wrf(ray,12+4*i,rdf(cam,0x3B4+24+4*i)*len*sign);  // third row of the view matrix points right
    wrf(ray,0x34,1);
    DWORD was=rdd(body,0x3C)&0x40; flag(body,0,0x40);
    BYTE hit=(*(RayFn**)scene)[0x2E0/4](scene,ray,0,0x40,0x200000,1,1);
    flag(body,was,0);
    if (!hit) return max;
    for (int i=0;i<3;i++) d+=(rdf(ray,0x28+4*i)-rdf(cam,0x30C+4*i))*rdf(cam,0x3B4+24+4*i)*sign;
    d-=20; return d<0?0 : d>max?max : d;
}
// Hide the player (and what he is holding) while zoomed in. Only the drawing is skipped: he still moves, can be hit and casts a shadow.
static BYTE *g_hide[9]; static int g_hideN; static DWORD g_hideFrame; static BOOL g_hideOn; static int g_hidden;
typedef void (__attribute__((thiscall)) *DrawFn)(void*, BYTE*, int); static DrawFn g_drawPiece;
static void markHidden(BYTE *cam) {
    typedef BYTE* (__attribute__((thiscall)) *GetFn)(void*, DWORD); BYTE *sys=*(BYTE**)(g_exe+0x30039C), *world=*(BYTE**)(sys+0x9B), *hero, *rig, *b;
    float d=-rdf(cam,0x465); BOOL aim=cam[0x4CA]!=0, back=cam[0x599]!=0; g_hideN=0;
    if (!(aim? d<180 : back && d<130) || !world) return;                   // once the camera has come in close, until it has pulled away again
    if (!(hero=(*(GetFn**)world)[0x58/4](world,rdd(cam,0x368))) || !*(BYTE**)(hero+8)) return;
    g_hide[g_hideN++]=*(BYTE**)(hero+8); rig=*(BYTE**)(hero+0x6C);
    for (int i=0, n=rig?(int)rdd(rig,0x69):0; i<n && i<8; i++) if ((b=(*(GetFn**)world)[0x54/4](world,rdd(rig,0x6D+56*i)))) g_hide[g_hideN++]=b;   // held weapon etc.
    g_hideFrame=rdd(sys,0x3C);
}
// Bullets are little flying models called BulletTrace; rockets, grenades and shells have other names. Note which objects are bullets when a gun
// takes one, then who fired it when it is launched, and skip drawing the player's. They still fly and hit as normal.
static int g_tracers; static BYTE *g_bullet[256]; static int g_bulletN; static struct { BYTE *base; DWORD t; } g_trace[64]; static int g_traceN; static DWORD g_traceT; static int g_traced;
typedef BYTE* (__attribute__((thiscall)) *TakeFn)(BYTE*); static TakeFn g_take;
static BYTE* __attribute__((fastcall)) takeBullet(BYTE *ammo, void *edx) {
    (void)edx; BYTE *o=g_take(ammo), *t=((TakeFn)(*(void***)ammo)[0x334/4])(ammo); const char *n = t? *(const char**)(t+4):NULL; int i=0; BOOL is = n && !strncmp(n,"BulletTrace",11);
    while (i<256 && i<g_bulletN && g_bullet[i]!=o) i++;
    if (is) { if (i>=g_bulletN || i>=256) g_bullet[g_bulletN++&255]=o; } else if (i<256 && i<g_bulletN) g_bullet[i]=NULL;
    return o;
}
static void __attribute__((fastcall)) launch(BYTE *p, void *edx, DWORD *shot) {
    (void)edx; typedef void (__attribute__((thiscall)) *Fn)(BYTE*, DWORD*); typedef BYTE* (__attribute__((thiscall)) *GetFn)(void*, DWORD);
    ((Fn)(g_exe+0xBA150))(p,shot);
    BYTE *o=*(BYTE**)(p+0x44), *base = o? *(BYTE**)(o+8):NULL, *sys=*(BYTE**)(g_exe+0x30039C), *world=*(BYTE**)(sys+0x9B); if (!base || !world) return;
    BOOL mine = g_tracers==0 || (*(GetFn**)world)[0x58/4](world,shot[0])==g_hero, known=FALSE; int i;
    for (i=0; i<256 && i<g_bulletN && !known; i++) known = g_bullet[i]==o;
    for (i=0; i<64; i++) if (g_trace[i].base==base) g_trace[i].base=NULL;  // the same model is reused by other shooters
    if (mine && known) { i=g_traceN++&63; g_trace[i].base=base; g_trace[i].t=g_traceT=rdd(sys,0x40); if (!g_traced++) logf_("First tracer hidden"); }
}
// The bright puff where a bullet lands: a part called Flash inside an effect called BulletImpact_something. Sparks, dust and blood are other parts.
static BOOL g_noFlash; static int g_flashed;
static const char *nameOf(BYTE *g) { BYTE *o = g? *(BYTE**)(g+0x54):NULL; const char *n = o? *(const char**)(o+4):NULL; return n? n:""; }
static BOOL isHitFlash(BYTE *piece) {
    BYTE *e=*(BYTE**)(piece+0x14), *m = e? *(BYTE**)(e+8):NULL, *g = m? *(BYTE**)(m+0x38):NULL;
    if (!g || strcmp(nameOf(g),"Flash") || strncmp(nameOf(*(BYTE**)(g+0x50)),"BulletImpact",12)) return FALSE;
    if (!g_flashed++) logf_("First hit flash hidden (%s)",nameOf(*(BYTE**)(g+0x50)));
    return TRUE;
}
static void __attribute__((fastcall)) drawPiece(void *view, void *edx, BYTE *piece, int how) {
    (void)edx;
    if (g_hideN && rdd(*(BYTE**)(g_exe+0x30039C),0x3C)-g_hideFrame<=1) {   // a cutscene or other camera stops updating this, so it lapses by itself
        BYTE *e=*(BYTE**)(piece+0x14), *m = e? *(BYTE**)(e+8):NULL, *g = m? *(BYTE**)(m+0x38):NULL;
        for (int up=0; g && up<6; up++, g=*(BYTE**)(g+0x50)) for (int i=0;i<g_hideN;i++) if (g==g_hide[i]) {
            if (!g_hidden++) logf_("Player hidden while zoomed (%d objects)",g_hideN);
            return;
        }
    }
    if (g_noFlash && isHitFlash(piece)) return;
    DWORD now=rdd(*(BYTE**)(g_exe+0x30039C),0x40);
    if (g_traceN && now-g_traceT<3072) {                                   // game clock, 1024 a second; entries lapse so a reused address can't vanish
        BYTE *e=*(BYTE**)(piece+0x14), *m = e? *(BYTE**)(e+8):NULL, *g = m? *(BYTE**)(m+0x38):NULL;
        for (int up=0; g && up<3; up++, g=*(BYTE**)(g+0x50)) for (int i=0;i<64;i++) if (g_trace[i].base==g && now-g_trace[i].t<3072) return;
    }
    g_drawPiece(view,piece,how);
}
static void __attribute__((fastcall)) camMove(BYTE *cam, void *edx) {
    (void)edx;
    float base = g_left? -g_side : g_side;
    if (cam[0x4CA]) { float x=rdf(cam,0x451); if (base<0 && x>0) wrf(cam,0x451,-x); }   // LT view: the game always uses the right shoulder
    else {                                                                 // not aiming or scoped
        if (g_swap && (int)(GetTickCount()-(DWORD)g_swap)<700) wrf(cam,0x4B2,0.5f);      // switch briskly, not at the usual slow drift
        float want=rdf(cam,0x479)*g_dist, room=rdf(cam,0x481), d = want<room? want:room, k;   // area's distance, distance to the nearest wall
        if (d<1) d=1;
        k=d/(500*g_dist); if (k>1) k=1;                                    // 500 = the game's normal distance
        float side=base<0?-base:base, sg=base<0?-1.f:1.f; side*=k; if (side>0) side=sideRoom(cam,side,sg);
        wrf(cam,0x47D,d); wrf(cam,0x451,side*sg); wrf(cam,0x455,g_up*k);
    }
    g_camMove(cam);
    if (g_hideOn) markHidden(cam);
}
// ---------------------------------------------------------------- bullets go where the crosshair is
// The game picks the target when the trigger is pulled, by a line from the camera that can catch things behind the player, and then fires from the
// gun, which is always on his right. Straight behind him that hardly shows; from either shoulder it does. So: start the line level with the player,
// pick the target again at the moment the bullet leaves, and from the hip start the bullet on the crosshair line too, as the game already does with LT.
typedef void (__attribute__((thiscall)) *OutFn)(BYTE*, float*); static int g_fixed;
static BOOL crossLine(BYTE *h, float *from, float *dir) {                  // camera position and crosshair direction; not for mounted guns or the other control mode
    BYTE *cam=*(BYTE**)(h+0xB54); float n=0; if (!cam || rdd(h,0xA4C)==1 || rdd(h,0xAD5)==5) return FALSE;
    for (int i=0;i<3;i++) { from[i]=rdf(cam,0x444+4*i); dir[i]=rdf(h,0xA72+4*i); n+=dir[i]*dir[i]; }
    if (!(n>1e-9f)) return FALSE;
    __asm__("fsqrt":"+t"(n)); for (int i=0;i<3;i++) dir[i]/=n;
    return TRUE;
}
static void __attribute__((fastcall)) lineStart(BYTE *h, void *edx, float *out) {
    (void)edx; float c[3],d[3]; ((OutFn)(g_exe+0x1CF060))(h,out);
    if (crossLine(h,c,d)) { float back=-rdf(*(BYTE**)(h+0xB54),0x465); if (back>0 && back<2000) for (int i=0;i<3;i++) out[i]+=d[i]*back; }
}
static BOOL firesBullets(BYTE *gun) {
    typedef BYTE* (__attribute__((thiscall)) *Get)(BYTE*); BYTE *a=((Get)(*(void***)gun)[0x328/4])(gun), *t = a? ((Get)(*(void***)a)[0x334/4])(a):NULL; const char *n = t? *(const char**)(t+4):NULL;
    return n && !strncmp(n,"BulletTrace",11);
}
static void __attribute__((fastcall)) bulletStart(BYTE *gun, void *edx, float *out) {
    (void)edx; float c[3],d[3],t=0; ((OutFn)(*(void***)gun)[0x34C/4])(gun,out); BYTE *h = g_hero? *(BYTE**)(g_hero+0x85A):NULL;
    if (!h || gun!=g_heroGun || !firesBullets(gun) || !crossLine(h,c,d)) return;
    for (int i=0;i<3;i++) t+=(out[i]-c[i])*d[i];                           // the point on the crosshair line level with the muzzle
    if (t>0) for (int i=0;i<3;i++) out[i]=c[i]+d[i]*t;
}
static void __attribute__((fastcall)) bulletLeaves(BYTE *hero, void *edx) {
    (void)edx; typedef BYTE* (__attribute__((thiscall)) *Get)(BYTE*); typedef void (__attribute__((thiscall)) *Go)(BYTE*);
    BYTE *gun=((Get)(*(void***)hero)[0x50C/4])(hero), *h=*(BYTE**)(hero+0x85A); float t[3];
    // Giving the squad an order while looking at an enemy sets "have a target" (D33), and with mouse aiming nothing clears it. The target is then a
    // point 3000 ahead of the player, not of the camera, while the crosshair stays in the middle of the screen, so shots land to the player's side.
    if (h && !h[0xD32]) h[0xD33]=0;
    // With LT the bullet starts where the camera was a frame ago, or nearer the player if something is in between. Put it back on the crosshair line.
    float c[3],d[3],k=0; float *s = gun? (float*)(gun+0x109):NULL;
    if (h && gun && gun==g_heroGun && h[0xB45] && firesBullets(gun) && crossLine(h,c,d)) {
        float p[3]; memcpy(p,s,12); for (int i=0;i<3;i++) k+=(p[i]-c[i])*d[i];
        if (k<0) k=0;
        for (int i=0;i<3;i++) p[i]=c[i]+d[i]*k;
        memcpy(s,p,12);
    }
    if (gun && h && rdd(h,0xA4C)!=1) { ((OutFn)(g_exe+0x1CF2D0))(h,t); ((OutFn)(*(void***)gun)[0x32C/4])(gun,t); if (!g_fixed++) logf_("First shot aimed at the crosshair"); }
    ((Go)(g_exe+0x812D0))(hero);
}
static BOOL hookCall(DWORD at, DWORD old, void *fn) {
    BYTE a[5]={0xE8},b[5]={0xE8}; INT32 r0=(INT32)(old-(at+5)), r1=(INT32)((BYTE*)fn-(g_exe+at+5)); memcpy(a+1,&r0,4); memcpy(b+1,&r1,4); return poke(at,a,b,5);
}
static void __attribute__((noinline)) hookAim(void) {
    static const BYTE o[6]={0xFF,0x90,0x4C,0x03,0,0}; BYTE n[6]={0xE8,0,0,0,0,0x90}; INT32 r=(INT32)((BYTE*)bulletStart-(g_exe+0x18C02E)); memcpy(n+1,&r,4);
    if (!GetPrivateProfileIntA("Weapons","HitCrosshair",1,g_ini)) return;
    int a=hookCall(0x1CF340,0x1CF060,(void*)lineStart), b=poke(0x18C029,o,n,6), c=hookCall(0x18C108,0x812D0,(void*)bulletLeaves);
    logf_("Bullets follow the crosshair: %d of 3",a+b+c);
}
static void __attribute__((noinline)) hookCamera(void) {
    BYTE o5[5]={0xE8},n5[5]={0xE8}; INT32 a=0x1CB3E0-0x1CC016, b=(INT32)((BYTE*)camMove-(g_exe+0x1CC016));
    g_side=ini_f("Camera","ShoulderOffset",0,-200,200); g_up=ini_f("Camera","Height",0,-100,200); g_dist=ini_f("Camera","Distance",1,0.4f,2);
    g_hideOn=GetPrivateProfileIntA("Camera","HidePlayerWhenAiming",0,g_ini)!=0;
    g_tracers=GetPrivateProfileIntA("Weapons","Tracers",2,g_ini);
    if (g_tracers!=2) {
        BYTE a5[5]={0xE8},b5[5]={0xE8}; INT32 r0=0xBA150-0xB90F2, r1=(INT32)((BYTE*)launch-(g_exe+0xB90F2)); memcpy(a5+1,&r0,4); memcpy(b5+1,&r1,4);
        g_take=(TakeFn)(g_exe+0x6E950); g_drawPiece=(DrawFn)(g_exe+0x25C680);
        BOOL ok = swapSlot(0x287CA8,0x6E950,(void*)takeBullet) && poke(0xB90ED,a5,b5,5) && swapSlot(0x2BDC34,0x25C680,(void*)drawPiece);
        logf_("Tracers hidden for %s: %d",g_tracers?"you":"everybody",ok);
    }
    g_noFlash=!GetPrivateProfileIntA("Weapons","HitFlash",1,g_ini);
    if (g_noFlash) { g_drawPiece=(DrawFn)(g_exe+0x25C680); logf_("Hit flash off: %d", *(void**)(g_exe+0x2BDC34)==(void*)drawPiece || swapSlot(0x2BDC34,0x25C680,(void*)drawPiece)); }
    if (g_side==0 && g_up==0 && g_dist==1 && !g_hideOn) return;
    memcpy(o5+1,&a,4); memcpy(n5+1,&b,4); g_camMove=(CamFn)(g_exe+0x1CB3E0);
    logf_("Camera: side %.0f, height %.0f, distance x%.2f: %s",g_side,g_up,g_dist, poke(0x1CC011,o5,n5,5)?"on":"game code did not match");
    if (g_hideOn && *(void**)(g_exe+0x2BDC34)!=(void*)drawPiece) { g_drawPiece=(DrawFn)(g_exe+0x25C680); logf_("Hide player when aiming: %d",swapSlot(0x2BDC34,0x25C680,(void*)drawPiece)); }
}
static void hookWeapons(void) {
    char b[32]; GetPrivateProfileStringA("Weapons","Spread","1",b,sizeof b,g_ini); g_spread=(float)atof(b); g_spread = g_spread<0?0 : g_spread>3?3 : g_spread;
    g_noRecoil = !GetPrivateProfileIntA("Weapons","Recoil",1,g_ini);
    g_foeSpread=ini_f("Enemies","Spread",1,0,5); g_hurt=ini_f("Enemies","DamageToYou",1,0,5);
    g_hit=ini_f("Weapons","Damage",1,0.1f,10);
    if (g_hit!=1) { g_takeHit=(HitFn)(g_exe+0x1A0CD0); logf_("Your damage x%.2f: %d",g_hit,swapSlot(0x2AE630,0x1A0CD0,(void*)takeHit)); }
    if (g_hurt!=1) {
        static const DWORD at[2]={0x193636,0x1930F9}; int n=0;
        for (int i=0;i<2;i++) { BYTE o5[5]={0xE8},n5[5]={0xE8}; INT32 r0=0x18B690-(INT32)(at[i]+5), r1=(INT32)((BYTE*)hurtHero-(g_exe+at[i]+5)); memcpy(o5+1,&r0,4); memcpy(n5+1,&r1,4); n+=poke(at[i],o5,n5,5); }
        logf_("Damage to you x%.2f: %d of 2",g_hurt,n);
    }
    if (g_spread!=1 || g_foeSpread!=1) {
        static const BYTE o1[8]={0x8B,0x80,0x50,0x03,0,0,0xFF,0xD0}; BYTE n1[8]={0x57,0xE8,0,0,0,0,0x66,0x90};   // push weapon / call spreadFor
        static const BYTE h0[4]={0,0,0,0x3F}, h1[4]={1,0,0,0x3F}, f0[4]={0,0,0x80,0x3F}, f1[4]={1,0,0x80,0x3F};
        INT32 rel=(INT32)((BYTE*)spreadFor-(g_exe+0x6D67B+6)); memcpy(n1+2,&rel,4);
        BOOL ok = poke(0x6D67B,o1,n1,8) && poke(0x1913F0,h0,h1,4) && poke(0x1913FC,f0,f1,4);
        if (!ok) g_spread=g_foeSpread=1;
        logf_("Player weapon spread x%.2f, enemy x%.2f: %s",g_spread,g_foeSpread,ok?"on":"game code did not match, left alone");
    }
    if (g_noRecoil) {                                                      // skip the random camera kick after each aimed shot
        static const BYTE a0[2]={0x75,0x0D}, a1[2]={0x90,0x90}, c0[6]={0x0F,0x85,0x0B,0x01,0,0}, c1[6]={0x90,0xE9,0x0B,0x01,0,0};
        logf_("No recoil: %d", poke(0x18C85D,a0,a1,2) && poke(0x18C866,c0,c1,6));
    }
}

// Update():  mov ecx,esi/call x5  ->  the second call reads the hero's input
static const BYTE pat[]={0x8B,0xCE,0xE8,0,0,0,0,0x8B,0xCE,0xE8,0,0,0,0,0x8B,0xCE,0xE8,0,0,0,0,0x8B,0xCE,0xE8,0,0,0,0,0x8B,0xCE,0xE8,0,0,0,0,0x8B,0x4D,0xF4,0x64};
// start of the target: ...mov ecx,[x]/mov eax,[esi+5F]/mov eax,[eax+684]
static const BYTE sig[]={0x55,0x8B,0xEC,0x83,0xEC,0x10,0x56,0x8B,0xF1,0x8B,0x0D}; static const BYTE sig2[]={0x8B,0x46,0x5F,0x8B,0x80,0x84,0x06,0,0};
static BOOL match(const BYTE*p){ for(int i=0;i<(int)sizeof pat;i++){ int w=(i%7)>=3&&i<35; if(!w&&p[i]!=pat[i]) return FALSE;} return TRUE; }
static BOOL installHook(void) {
    IMAGE_NT_HEADERS*nt=(IMAGE_NT_HEADERS*)(g_exe+((IMAGE_DOS_HEADER*)g_exe)->e_lfanew); IMAGE_SECTION_HEADER*s=IMAGE_FIRST_SECTION(nt);
    BYTE*a=g_exe+s->VirtualAddress,*e=a+s->Misc.VirtualSize-sizeof pat,*site=NULL; int n=0;
    for(;a<e;a++) if(*a==0x8B&&match(a)) {
        BYTE*c=a+9, *t=c+5+*(INT32*)(c+1);
        if (t>g_exe && t<e && !memcmp(t,sig,sizeof sig) && !memcmp(t+15,sig2,sizeof sig2)) { site=c; n++; }
    }
    if (n!=1) { logf_("Hook point matches: %d (expected 1). Unsupported game version; only buttons and menus will work.",n); return FALSE; }
    g_orig=(HeroFn)(site+5+*(INT32*)(site+1));
    DWORD old; if(!VirtualProtect(site,5,PAGE_EXECUTE_READWRITE,&old)){ logf_("VirtualProtect failed %lu",GetLastError()); return FALSE; }
    *(INT32*)(site+1)=(INT32)((BYTE*)heroInput-(site+5));
    VirtualProtect(site,5,old,&old); FlushInstructionCache(GetCurrentProcess(),site,5);
    g_known = site-g_exe==0x1B3135; if (g_known) { hookPrompts(); hookUse(); hookWeapons(); hookCamera(); hookAim(); }
    logf_("Hooked hero input at +0x%X -> +0x%X",(unsigned)(site-g_exe),(unsigned)((BYTE*)g_orig-g_exe)); return TRUE;
}

// ---------------------------------------------------------------- worker: polls pad, presses keys
static BOOL focused(void){ DWORD pid=0; HWND w=GetForegroundWindow(); if(!w) return FALSE; GetWindowThreadProcessId(w,&pid); return pid==GetCurrentProcessId(); }
// ---------------------------------------------------------------- HUD size
// Text, icons and menus are laid out in pixels for 2003 screens. The window and graphics device are created at the real
// resolution, then the layout code is told the screen is smaller and every viewport is scaled back up to match.
static int g_rw,g_rh,g_lw,g_lh,g_fw,g_fh; static BOOL g_starting; static float g_hud, g_crossWant=1; static volatile float g_cross=1;                        // real size, layout size, wanted scale (0 = automatic)
typedef void (__attribute__((thiscall)) *InitFn)(BYTE*, void*); static InitFn g_drawInit;
typedef void (__attribute__((thiscall)) *SizeFn)(BYTE*, int, int); static SizeFn g_resize;
typedef void (__attribute__((thiscall)) *ViewFn)(BYTE*, float,float,float,float); static ViewFn g_view;
static void wrd(BYTE*p,int o,DWORD v){ memcpy(p+o,&v,4); }
static void realSize(BYTE *sys) { if (g_lw && (int)rdd(sys,0x6F)==g_lw && (int)rdd(sys,0x73)==g_lh) { wrd(sys,0x6F,g_rw); wrd(sys,0x73,g_rh); } }
static void layoutSize(BYTE *sys, BYTE *draw) {
    int w=(int)rdd(draw,0x84), h=(int)rdd(draw,0x88); g_lw=g_lh=0; g_cross=g_crossWant; if (w<640||h<480) return;
    float k = g_hud>0? g_hud : h/720.f; if (h/k<480) k=h/480.f;
    if (k<=1.01f) return;
    g_rw=w; g_rh=h; g_lh=(int)(h/k+0.5f); g_lw=(int)((float)w*g_lh/h+0.5f);
    wrd(draw,0x84,g_lw); wrd(draw,0x88,g_lh); wrd(sys,0x6F,g_lw); wrd(sys,0x73,g_lh);
    g_cross=g_crossWant*g_lh/g_rh;                                        // crosshair size is relative to its original on-screen size
    logf_("HUD scale %.2f: drawing %dx%d, layout %dx%d",k,g_rw,g_rh,g_lw,g_lh);
}
static void __attribute__((fastcall)) drawInit(BYTE *draw, void *edx, void *wnd) {
    (void)edx; BYTE *sys=*(BYTE**)(g_exe+0x30039C); realSize(sys);
    if (g_fw) {                                                            // ini Resolution=: only if the monitor really offers it
        DEVMODEA m; BOOL ok=FALSE; memset(&m,0,sizeof m); m.dmSize=sizeof m;
        for (DWORD i=0; !ok && EnumDisplaySettingsA(NULL,i,&m); i++) ok = (int)m.dmPelsWidth==g_fw && (int)m.dmPelsHeight==g_fh;
        logf_("Game asked for %lux%lu, ini wants %dx%d (%s)",rdd(sys,0x6F),rdd(sys,0x73),g_fw,g_fh,ok?"used":"not offered by this monitor, ignored");
        if (ok) { wrd(sys,0x6F,g_fw); wrd(sys,0x73,g_fh); }
    }
    // Moving the window sends a resize message straight back here; the layout size must not change until the device exists.
    g_lw=0; g_starting=TRUE; g_drawInit(draw,wnd); g_starting=FALSE;
    logf_("Graphics device created at %lux%lu",rdd(draw,0x137B),rdd(draw,0x137F));
    layoutSize(sys,draw);
}
static void __attribute__((fastcall)) drawResize(BYTE *draw, void *edx, int w, int h) {
    (void)edx; BYTE *sys=*(BYTE**)(g_exe+0x30039C); 
    if (g_starting || !draw[0x33]) { g_resize(draw,w,h); return; }
    realSize(sys); g_resize(draw,w,h); layoutSize(sys,draw);
}
static void __attribute__((fastcall)) setView(BYTE *draw, void *edx, float x, float y, float w, float h) {
    (void)edx;
    if (g_lw) {                                                            // always the screen: shadow textures set their own viewport on the device directly
        float kx=(float)g_rw/g_lw, ky=(float)g_rh/g_lh; int x0=(int)(x*kx+0.5f), y0=(int)(y*ky+0.5f), x1=(int)((x+w)*kx+0.5f), y1=(int)((y+h)*ky+0.5f);
        if (x1>g_rw) x1=g_rw;
        if (y1>g_rh) y1=g_rh;
        x=(float)x0; y=(float)y0; w=(float)(x1-x0); h=(float)(y1-y0);
    }
    g_view(draw,x,y,w,h);
}
// The game writes "Resolution=WxH" to its settings file; keep the real one there.
typedef int (__cdecl *FmtFn)(char*, const char*, ...); static FmtFn g_fmt;
static int __cdecl saveRes(char *buf, const char *fmt, int w, int h) { if (g_lw && w==g_lw && h==g_lh) { w=g_rw; h=g_rh; } return g_fmt(buf,fmt,w,h); }
static BOOL swapSlot(DWORD slot, DWORD expect, void *fn); static BOOL poke(DWORD at, const BYTE *old, const BYTE *new_, int n);
static void __attribute__((noinline)) hookDisplay(void) {
    BYTE *p=g_exe+0x23AD3; DWORD o; char b[32];
    GetPrivateProfileStringA("Display","HudScale","0",b,sizeof b,g_ini); g_hud=(float)atof(b); if (g_hud>6) g_hud=6;
    GetPrivateProfileStringA("Display","Resolution","",b,sizeof b,g_ini); char *x=strpbrk(b,"xX"); g_fw=atoi(b); g_fh=x?atoi(x+1):0; if (g_fw<640||g_fh<480) g_fw=g_fh=0;
    if (g_exeSize>=0x400000) {
        // The crosshair is drawn at "1.0 x texture size"; make the game read that 1.0 from here. Scopes work out their own size and are unaffected.
        BYTE o8[8]={0xF3,0x0F,0x10,0x05}, n8[8]={0xF3,0x0F,0x10,0x05}; BYTE *one=g_exe+0x278858; void *mine=(void*)&g_cross; memcpy(o8+4,&one,4); memcpy(n8+4,&mine,4);
        GetPrivateProfileStringA("Display","CrosshairScale","1",b,sizeof b,g_ini); g_crossWant=(float)atof(b); g_crossWant = g_crossWant<0.1f?0.1f : g_crossWant>6?6 : g_crossWant; g_cross=g_crossWant;
        logf_("Crosshair size x%.2f: %s",g_crossWant, poke(0x1A74D4,o8,n8,8)?"on":"game code did not match");
    }
    if (g_hud>0 && g_hud<=1.01f && !g_fw) return;                          // nothing to do
    if (g_exeSize<0x400000 || p[0]!=0xE8 || p+5+*(INT32*)(p+1)!=g_exe+0x2AC16 || *(BYTE**)(g_exe+0x2BCC2C)!=g_exe+0x20F100
        || *(BYTE**)(g_exe+0x2BCBEC)!=g_exe+0x20F2F0 || *(BYTE**)(g_exe+0x2BCAD8)!=g_exe+0x210FD0) return;
    if (!VirtualProtect(p,5,PAGE_EXECUTE_READWRITE,&o)) return;
    g_fmt=(FmtFn)(g_exe+0x2AC16); *(INT32*)(p+1)=(INT32)((BYTE*)saveRes-(p+5)); VirtualProtect(p,5,o,&o); FlushInstructionCache(GetCurrentProcess(),p,5);
    g_drawInit=(InitFn)(g_exe+0x20F100); g_resize=(SizeFn)(g_exe+0x20F2F0); g_view=(ViewFn)(g_exe+0x210FD0);
    swapSlot(0x2BCAD8,0x210FD0,(void*)setView); swapSlot(0x2BCBEC,0x20F2F0,(void*)drawResize); swapSlot(0x2BCC2C,0x20F100,(void*)drawInit);
}
static int g_sw0,g_sh0; static BOOL g_dpi;
// The game never tells Windows it handles display scaling, so at 125%/150% its window is blown up past the screen edge.
static void fixScaling(void) {
    g_sw0=GetSystemMetrics(SM_CXSCREEN); g_sh0=GetSystemMetrics(SM_CYSCREEN);
    if (!GetPrivateProfileIntA("Display","FixScaling",1,g_ini)) return;
    HMODULE u=GetModuleHandleA("user32.dll"); typedef BOOL (WINAPI *Ctx)(HANDLE);
    Ctx f=(Ctx)(void*)GetProcAddress(u,"SetProcessDpiAwarenessContext");
    g_dpi = (f && f((HANDLE)(INT_PTR)-3)) || SetProcessDPIAware();
}
static void logWindow(void) {
    static RECT last; RECT w,c; HWND h=GetForegroundWindow(); if(!GetWindowRect(h,&w)||!GetClientRect(h,&c)||!memcmp(&w,&last,sizeof w)) return; last=w;
    logf_("Window %ld,%ld to %ld,%ld, picture %ldx%ld, screen %dx%d",w.left,w.top,w.right,w.bottom,c.right,c.bottom,GetSystemMetrics(SM_CXSCREEN),GetSystemMetrics(SM_CYSCREEN));
}
static DWORD WINAPI worker(void*u) {
    (void)u; int slot=-1; DWORD scan=0, block=0, l3t=0, wl=0, was=~0u; int mode=-1; float cx=0,cy=0; DWORD prev=GetTickCount();
    for(;;Sleep(4)) {
        DWORD now=GetTickCount(); XSTATE s; memset(&s,0,sizeof s); float dt=(now-prev)/1000.f; prev=now; if(dt>0.05f)dt=0.05f;
        if (slot>=0 && xget(slot,&s)) { logf_("Controller %d disconnected",slot); slot=-1; scan=now; }
        if (slot<0 && now-scan>1000) { scan=now; for(int i=0;i<4;i++) if(!xget(i,&s)){ slot=i; logf_("Controller found in slot %d",i); break; } }
        g_have = slot>=0;
        BOOL foc=focused(); if(foc && now-wl>1000){ wl=now; logWindow(); }
        BOOL on = slot>=0 && foc;
        EnterCriticalSection(&g_cs); g_pad=s.p; g_on=on; LeaveCriticalSection(&g_cs);
        if (!on) { g_btn=0; releaseAll(); mode=-1; was=~0u; continue; }

        DWORD b=s.p.b; if(s.p.lt>C.trig)b|=LT; if(s.p.rt>C.trig)b|=RT;
        if(b&L3){ if(!l3t)l3t=now|1; if((int)(now-l3t)>=C.dropMs)b|=L3HOLD; } else { if(l3t && (int)(now-l3t)<C.dropMs) b|=L3TAP; l3t=0; }
        if(s.p.ly>18000)b|=SUP; if(s.p.ly<-18000)b|=SDOWN; if(s.p.lx<-18000)b|=SLEFT; if(s.p.lx>18000)b|=SRIGHT;

        for (int i=0;i<N(game);i++) if (game[i].key==0xA003 && (b&~was&game[i].btn)) InterlockedExchange(&g_useAt,(LONG)(now|1));
        was=b;
        int m = g_lastHook && (int)(now-(DWORD)g_lastHook)<200;           // 1 = in control of the hero, 0 = menus/map/cutscenes
        if (m!=mode) { releaseAll(); block=b; mode=m; cx=cy=0; }      // a button held across the switch must be let go first
        block&=b; b&=~block; g_btn = m? b:0;
        if (m) { apply(game,N(game),0,b); apply(also,N(also),N(game)+N(menu),b); }
        else {
            apply(menu,N(menu),N(game),b);
            float ux,uy,k=stick(s.p.rx,s.p.ry,C.dzR,&ux,&uy);
            if(k>0){ k=k*k*C.cursor*dt; cx+=ux*k; cy-=uy*k; int ix=(int)cx, iy=(int)cy; cx-=ix; cy-=iy;
                if(ix||iy){ INPUT in; memset(&in,0,sizeof in); in.type=INPUT_MOUSE; in.mi.dx=ix; in.mi.dy=iy; in.mi.dwFlags=MOUSEEVENTF_MOVE; SendInput(1,&in,sizeof in);} }
        }
    }
}

static void hidePad(void);
static void initOnce(void) {
    static volatile LONG done; if (InterlockedExchange(&done,1)) return;
    logf_("FFController 1.8"); logf_("HUD scaling: %s", g_drawInit? "on":"off (HudScale=1 or unsupported version)"); logf_("Screen before scaling fix %dx%d, after %dx%d, fix applied: %d",g_sw0,g_sh0,GetSystemMetrics(SM_CXSCREEN),GetSystemMetrics(SM_CYSCREEN),g_dpi);
    char sys[MAX_PATH]; static const char*names[]={"xinput1_4.dll","xinput1_3.dll","xinput9_1_0.dll"}; HMODULE h=NULL;
    for(int i=0;i<3&&!h;i++){ UINT n=GetSystemDirectoryA(sys,sizeof sys); snprintf(sys+n,sizeof sys-n,"\\%s",names[i]); h=LoadLibraryA(sys); }
    if(h){ xget=(XGet)(void*)GetProcAddress(h,"XInputGetState"); xset=(XSet)(void*)GetProcAddress(h,"XInputSetState"); xcaps=(XCaps)(void*)GetProcAddress(h,"XInputGetCapabilities"); }
    if(!xget){ logf_("No system XInput found"); return; }
    logf_("Using %s",sys);
    hidePad(); loadCfg(); g_hooked=installHook();
    CloseHandle(CreateThread(NULL,0,worker,NULL,0,NULL));
}

// ---------------------------------------------------------------- exports
static DWORD WINAPI gameGetState(DWORD i, XSTATE*s){ (void)i;(void)s; initOnce(); return ERROR_DEVICE_NOT_CONNECTED; }
// Point the game's own import straight at the stub above, so overlays that wrap XInput can't hand it a real pad.
static void hidePad(void) {
    IMAGE_NT_HEADERS*nt=(IMAGE_NT_HEADERS*)(g_exe+((IMAGE_DOS_HEADER*)g_exe)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR*d=(IMAGE_IMPORT_DESCRIPTOR*)(g_exe+nt->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (;d->Name;d++) if (!_stricmp((char*)g_exe+d->Name,"XINPUT9_1_0.dll")) {
        void**t=(void**)(g_exe+d->FirstThunk); DWORD o;                  // only one import: XInputGetState
        if (VirtualProtect(t,4,PAGE_READWRITE,&o)) { *t=(void*)gameGetState; VirtualProtect(t,4,o,&o); }
    }
}
DWORD WINAPI XInputGetState_(DWORD i, XSTATE*s) {
    BYTE*ra=(BYTE*)__builtin_return_address(0); initOnce();
    // The game's own half-finished pad code has the buttons in the wrong order, so it is told there is no pad.
    if (ra>=g_exe && ra<g_exe+g_exeSize) return ERROR_DEVICE_NOT_CONNECTED;
    return xget? xget(i,s) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputSetState_(DWORD i, void*v){ initOnce(); return xset? xset(i,v):ERROR_DEVICE_NOT_CONNECTED; }
DWORD WINAPI XInputGetCapabilities_(DWORD i, DWORD f, void*c){ initOnce(); return xcaps? xcaps(i,f,c):ERROR_DEVICE_NOT_CONNECTED; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID r) {
    (void)r;
    if (why==DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h); InitializeCriticalSection(&g_cs);
        g_exe=(BYTE*)GetModuleHandleA(NULL); g_exeSize=((IMAGE_NT_HEADERS*)(g_exe+((IMAGE_DOS_HEADER*)g_exe)->e_lfanew))->OptionalHeader.SizeOfImage;
        GetModuleFileNameA(h,g_dir,sizeof g_dir); char*q=strrchr(g_dir,'\\'); if(q)*q=0;
        snprintf(g_ini,sizeof g_ini,"%s\\FFController.ini",g_dir);
        char t[MAX_PATH]; GetTempPathA(sizeof t,t); snprintf(g_log,sizeof g_log,"%sFFController.log",t);
        hidePad();
        { char gl[MAX_PATH]; snprintf(gl,sizeof gl,"%s\\FFController.log",g_dir); DeleteFileA(gl); FILE*f=fopen(gl,"a"); if(f){ fclose(f); strcpy(g_log,gl); } }
        DeleteFileA(g_log); hookDisplay();   // the renderer can start before the first input call
        fixScaling();   // must happen before the game creates a window
    } else if (why==DLL_PROCESS_DETACH) releaseAll();   // never leave a key stuck down in Windows
    return TRUE;
}
