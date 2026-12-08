// GTA:SA Draw Distance (AML) - ARM32 + ARM64 port
// Original: RusJJ (MIT). ARM64 port: symbol based (libGTASA.so arm64 exports the names used below),
// so no hardcoded libGTASA offsets are needed on 64-bit.
#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#include <dlfcn.h>
#include <link.h>
#include <string.h>

#include "isautils.h"
ISAUtils* sautils = nullptr;

#ifdef DD_OWN_NEW
/* The game process uses the system libstdc++.so, NOT libc++_shared.so. To avoid depending on any C++
 * runtime library, build with -DDD_OWN_NEW and these (hidden) allocators. */
#include <stdlib.h>
#include <new>
#define DD_HIDDEN /* libc++ declares these with default visibility, cannot be hidden */
DD_HIDDEN void* operator new(size_t n) { return malloc(n ? n : 1); }
DD_HIDDEN void* operator new[](size_t n) { return malloc(n ? n : 1); }
DD_HIDDEN void* operator new(size_t n, const std::nothrow_t&) noexcept { return malloc(n ? n : 1); }
DD_HIDDEN void* operator new[](size_t n, const std::nothrow_t&) noexcept { return malloc(n ? n : 1); }
DD_HIDDEN void operator delete(void* p) noexcept { free(p); }
DD_HIDDEN void operator delete[](void* p) noexcept { free(p); }
DD_HIDDEN void operator delete(void* p, size_t) noexcept { free(p); }
DD_HIDDEN void operator delete[](void* p, size_t) noexcept { free(p); }
#endif

MYMODCFG(net.rusjj.gtasa.drawdistance, GTA:SA Draw Distance, 1.2, RusJJ)
NEEDGAME(com.rockstargames.gtasa)
BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.aml, 1.0)
END_DEPLIST()

/* Saves */
uintptr_t pGTASA = 0;
unsigned int nStreamingMemoryOverride;
unsigned int nWaterBlocksToRender = 0;
float fRealAspectRatio = 0.0f;
float fAspectRatioScaler = 0.0f;
float flDontGetCfgValueEveryTick = 0.0f;

/* Configs */
ConfigEntry* pNearClipOverride;
ConfigEntry* pDrawDistanceOverride;
ConfigEntry* pStreamingDistanceScale;
ConfigEntry* pHiWaterDistanceScale;

/* Lib Pointers */
void* maincamera; // RwCamera*
int* streamingMemoryAvailable;
float* pDrawAspectRatio = nullptr; // CDraw::ms_fAspectRatio (ARM64 only)
int16_t* pBlocksToBeRenderedOutsideWorldX;
int16_t* pBlocksToBeRenderedOutsideWorldY;

/* CCamera::LODDistMultiplier / GenerationDistMultiplier (offsets from the libGTASA debug info) */
#define CAM_LODDIST_OFF  BYBIT(236, 244)
#define CAM_GENDIST_OFF  BYBIT(240, 248)

/* ---------------------------------------------------------------- hooks */
DECL_HOOK(void*, RwCameraSetNearClipPlane, void* self, float a1)
{
    if(self == maincamera && pNearClipOverride->GetFloat() > 0.0f)
        return RwCameraSetNearClipPlane(self, pNearClipOverride->GetFloat());
    return RwCameraSetNearClipPlane(self, a1);
}
DECL_HOOK(void*, RwCameraSetFarClipPlane, void* self, float a1)
{
    if(self == maincamera && pDrawDistanceOverride->GetInt() > 200)
        return RwCameraSetFarClipPlane(self, pDrawDistanceOverride->GetFloat());
    return RwCameraSetFarClipPlane(self, a1);
}

DECL_HOOK(void*, CameraCreate, void* a1, void* a2, int a3)
{
    maincamera = CameraCreate(a1, a2, a3);
    return maincamera;
}

static void UpdateRealAspectRatio()
{
    if(fRealAspectRatio > 0.0f || pDrawAspectRatio == nullptr) return;
    float ar = *pDrawAspectRatio;
    if(ar > 0.01f)
    {
        if(ar < 1.0f) ar = 1.0f / ar;
        fRealAspectRatio = ar;
    }
}

DECL_HOOK(void*, CameraProcess, uintptr_t self)
{
    UpdateRealAspectRatio();
    float ar = (fRealAspectRatio > 0.0f) ? fRealAspectRatio : (4.0f / 3.0f);
    fAspectRatioScaler = ar * 0.75f * pStreamingDistanceScale->GetFloat(); // AspectRatio / 4:3

    void* ret = CameraProcess(self);
    *(float*)(self + CAM_LODDIST_OFF) *= fAspectRatioScaler;
    *(float*)(self + CAM_GENDIST_OFF) *= fAspectRatioScaler;
    return ret;
}

DECL_HOOK(void*, CStreamingUpdate, void* self)
{
    if(*streamingMemoryAvailable < nStreamingMemoryOverride)
        *streamingMemoryAvailable = nStreamingMemoryOverride;
    return CStreamingUpdate(self);
}

/* ------------------------------------------------------------- SAUtils */
#define DEFAULT_DRAWDISTANCE 800.0f
char szRetDrawDistanceSlider[12];
void RealDrawDistanceChanged(int oldVal, int newVal)
{
    pDrawDistanceOverride->SetInt(newVal);
    cfg->Save();
}
const char* RealDrawDistanceDraw(int nNewValue)
{
    sprintf(szRetDrawDistanceSlider, "x%.2f", (nNewValue / DEFAULT_DRAWDISTANCE));
    return szRetDrawDistanceSlider;
}
void StreamingDistanceChanged(int oldVal, int newVal)
{
    pStreamingDistanceScale->SetFloat(0.01f * newVal);
    cfg->Save();
}
const char* StreamingDistanceDraw(int nNewValue)
{
    sprintf(szRetDrawDistanceSlider, "x%.2f", (nNewValue / 100.0f));
    return szRetDrawDistanceSlider;
}
void HiWaterDistanceChanged(int oldVal, int newVal)
{
    pHiWaterDistanceScale->SetFloat(0.01f * newVal);
    flDontGetCfgValueEveryTick = pHiWaterDistanceScale->GetFloat();
    cfg->Save();
}
const char* HiWaterDistanceDraw(int nNewValue)
{
    sprintf(szRetDrawDistanceSlider, "%d%%", nNewValue);
    return szRetDrawDistanceSlider;
}

#ifdef AML32
/* ============================================================ ARM32 ===== */
#define THUMB_ADDRESS(_address)   ((_address) | 1)
uintptr_t pointerWaterBlocksToRender = 0;

TARGET_THUMB ASM_NAKED void HitWaterBlock_JMP()
{
    __asm(
    ".hidden nWaterBlocksToRender\n"
    ".hidden pointerWaterBlocksToRender\n"
    ".thumb\n"
        "PUSH {R1}\n" // Backup R1
        "LDR R1, =(nWaterBlocksToRender - 100001f - 2*(100002f-100001f))\n" // Copy contents of variable to R0
        "100001:\nADD R1, PC\n100002:\n"
        "LDR R1, [R1]\n"

        "CMP R0, R1\n" // Compare R0=nWaterBlocksToRender with R1=m_NumBlocksOutsideWorldToBeRendered
        "POP {R1}\n" // Bring back R1

        "IT GT\n"
        "POPGT {R4,R5,R7,PC}\n"
        "LDR R1, =(0x6777C4 - 0x59869C)\n"

        "PUSH {R0,R1}\n"
        "LDR R0, =(pointerWaterBlocksToRender - 100001f - 2*(100002f-100001f))\n" // Copy contents of variable to R0
        "100001:\nADD R0, PC\n100002:\n"
        "LDR R0, [R0]\n"
        "STR R0, [SP, #4]\n"
        "POP {R0,PC}\n"
    );
}

void CodeRedirect(uintptr_t address, uintptr_t newAddress, bool isThumb)
{
    if(isThumb)
    {
        char code[12];
        unsigned int sizeOfData = 0;

        if (address % 4 == 0)
        {
            *(uint32_t*)(code + 0) = 0xF000F8DF;
            *(const void**)(code + 4) = (const void*)newAddress;
            sizeOfData = 8;
        }
        else
        {
            *(uint32_t*)(code + 0) = 0xBF00;
            *(uint32_t*)(code + 2) = 0xF000F8DF;
            *(const void**)(code + 6) = (const void*)newAddress;
            sizeOfData = 10;
        }
        aml->Write(address, (uintptr_t)code, sizeOfData);
        return;
    }

    char code[8];
    *(uint32_t*)(code + 0) = 0xE51FF004;
    *(const void**)(code + 4) = (const void*)newAddress;
    aml->Write(address, (uintptr_t)code, sizeof(code));
}

typedef float (*RetFloatFn)();

static void SetupGame()
{
    fRealAspectRatio = ((RetFloatFn)(pGTASA + 0x18E984))();
    if(fRealAspectRatio < 1.0f) fRealAspectRatio = 1.0f / fRealAspectRatio;
    streamingMemoryAvailable = (int*)(pGTASA + 0x685FA0);

    if(nWaterBlocksToRender > 1)
    {
        if(nWaterBlocksToRender > 70) // Default value is 0-69 (70) so don`t override if not necessary
        {
            pBlocksToBeRenderedOutsideWorldX = new int16_t[nWaterBlocksToRender];
            aml->Write(pGTASA + 0x6777C4, (uintptr_t)&pBlocksToBeRenderedOutsideWorldX, sizeof(void*));

            pBlocksToBeRenderedOutsideWorldY = new int16_t[nWaterBlocksToRender];
            aml->Write(pGTASA + 0xA1C05C, (uintptr_t)&pBlocksToBeRenderedOutsideWorldY, sizeof(void*));
        }
        --nWaterBlocksToRender;
        pointerWaterBlocksToRender = (pGTASA + 0x598694) | 1;
        CodeRedirect(pGTASA + 0x59868C, (uintptr_t)&HitWaterBlock_JMP, true); // From FLA
    }

    HOOKPLT(RwCameraSetNearClipPlane, pGTASA + 0x670C9C);
    HOOKPLT(RwCameraSetFarClipPlane, pGTASA + 0x6740CC);
    HOOKPLT(CameraCreate, pGTASA + 0x675174);
    HOOKPLT(CameraProcess, pGTASA + 0x6717BC);
    HOOKPLT(CStreamingUpdate, pGTASA + 0x673898);

    if(cfg->Bind("MoreOftenPopulationUpdate", "1")->GetBool())
    {
        aml->Unprot(pGTASA + 0x3F40C0, sizeof(char));
        *(char*)(pGTASA + 0x3F40C0) = 2;
    }

    // Do not delete vehicles behind the player camera
    bool bRemoveCarsBehind = cfg->Bind("DontRemoveVehicleBehindCamera", "1")->GetBool();
    if(bRemoveCarsBehind) aml->PlaceJMP(pGTASA + 0x2EC660, pGTASA + 0x2EC6D6);

    // Do not delete peds behind the player camera
    if(cfg->Bind("DontRemovePedBehindCamera", "1")->GetBool())
        aml->PlaceJMP(pGTASA + 0x4CE4EA, pGTASA + 0x4CE55C);

    if(cfg->Bind("SpawnVehiclesInFrontOfPlayer", "1")->GetBool())
    {
        if(!bRemoveCarsBehind) aml->PlaceJMP(pGTASA + 0x2E864E, pGTASA + 0x2E8670);
    }
    else
    {
        if(bRemoveCarsBehind)
        {
            aml->Unprot(pGTASA + 0x2E866F, sizeof(char));
            *(char*)(pGTASA + 0x2E866F) = 0xDB;
        }
    }
}

#else
/* ============================================================ ARM64 ===== */
static void* hGTASA = nullptr;
static void* Sym(const char* name)
{
    void* p = dlsym(hGTASA, name);
    if(!p) logger->Error("Symbol not found in libGTASA.so: %s", name);
    return p;
}
static bool Hook64(void* fn, void* hook, void** orig, const char* name)
{
    if(!fn) return false;
    if(!aml->Hook(fn, hook, orig)) { logger->Error("Hook failed: %s", name); return false; }
    return true;
}
#define HOOK64(_name, _sym) Hook64(Sym(_sym), (void*)&HookOf_##_name, (void**)&_name, _sym)

/* Find 8-byte slots (GOT entries) inside libGTASA's writable segments holding exactly 'value' */
struct SlotScan { void* value; uintptr_t found[8]; int count; int overflow; };
static int ScanCb(struct dl_phdr_info* info, size_t, void* data)
{
    SlotScan* s = (SlotScan*)data;
    if(!info->dlpi_name || !strstr(info->dlpi_name, "libGTASA.so")) return 0;
    for(int i = 0; i < info->dlpi_phnum; ++i)
    {
        const ElfW(Phdr)& ph = info->dlpi_phdr[i];
        if(ph.p_type != PT_LOAD || !(ph.p_flags & PF_W)) continue;
        uintptr_t b = info->dlpi_addr + ph.p_vaddr;
        for(uintptr_t a = b; a + 8 <= b + ph.p_memsz; a += 8)
        {
            if(*(void**)a == s->value)
            {
                if(s->count < 8) s->found[s->count++] = a; else s->overflow = 1;
            }
        }
    }
    return 1;
}

/* CWaterLevel::BlockHit(int,int) contains "cmp wN, #69" (0x45): "store block while count <= 69".
 * We enlarge the arrays (by redirecting their GOT slots) and raise that limit. */
static void SetupWater()
{
    unsigned int limit = nWaterBlocksToRender;
    if(limit <= 70) return; // vanilla
    if(limit > 4096) limit = 4096;

    uint32_t* fn = (uint32_t*)Sym("_ZN11CWaterLevel8BlockHitEii");
    void* symX = Sym("_ZN11CWaterLevel33m_BlocksToBeRenderedOutsideWorldXE");
    void* symY = Sym("_ZN11CWaterLevel33m_BlocksToBeRenderedOutsideWorldYE");
    if(!fn || !symX || !symY) { logger->Error("Water: symbols missing, skipped"); return; }

    uint32_t* cmpInsn = nullptr;
    for(int i = 0; i < 64; ++i)
    {
        uint32_t w = fn[i];
        // SUBS WZR, Wn, #imm12 (CMP Wn, #imm)  &&  imm12 == 0x45
        if((w & 0xFFC0001F) == 0x7100001F && ((w >> 10) & 0xFFF) == 0x45) { cmpInsn = &fn[i]; break; }
    }
    SlotScan sx = { symX, {0}, 0, 0 }, sy = { symY, {0}, 0, 0 };
    dl_iterate_phdr(ScanCb, &sx);
    dl_iterate_phdr(ScanCb, &sy);
    if(!cmpInsn || sx.count < 1 || sy.count < 1 || sx.overflow || sy.overflow || sx.count > 4 || sy.count > 4)
    {
        logger->Error("Water: patch points not found (cmp=%p, X slots=%d, Y slots=%d), skipped", cmpInsn, sx.count, sy.count);
        return;
    }

    pBlocksToBeRenderedOutsideWorldX = new int16_t[limit]();
    pBlocksToBeRenderedOutsideWorldY = new int16_t[limit]();
    for(int i = 0; i < sx.count; ++i) { void* p = pBlocksToBeRenderedOutsideWorldX; aml->Write(sx.found[i], (uintptr_t)&p, sizeof(void*)); }
    for(int i = 0; i < sy.count; ++i) { void* p = pBlocksToBeRenderedOutsideWorldY; aml->Write(sy.found[i], (uintptr_t)&p, sizeof(void*)); }

    uint32_t patched = (*cmpInsn & ~(0xFFFu << 10)) | (((limit - 1) & 0xFFFu) << 10);
    aml->Write((uintptr_t)cmpInsn, (uintptr_t)&patched, sizeof(patched));
    logger->Info("Water blocks limit: %u (X slots %d, Y slots %d)", limit, sx.count, sy.count);
}

static void SetupGame()
{
    hGTASA = dlopen("libGTASA.so", RTLD_NOW);
    if(!hGTASA) { logger->Error("dlopen(libGTASA.so) failed"); return; }

    streamingMemoryAvailable = (int*)Sym("_ZN10CStreaming18ms_memoryAvailableE");
    pDrawAspectRatio = (float*)Sym("_ZN5CDraw15ms_fAspectRatioE");

    HOOK64(RwCameraSetNearClipPlane, "_Z24RwCameraSetNearClipPlaneP8RwCameraf");
    HOOK64(RwCameraSetFarClipPlane,  "_Z23RwCameraSetFarClipPlaneP8RwCameraf");
    HOOK64(CameraCreate,             "_Z12CameraCreateiii");
    HOOK64(CameraProcess,            "_ZN7CCamera7ProcessEv");
    if(streamingMemoryAvailable) HOOK64(CStreamingUpdate, "_ZN10CStreaming6UpdateEv");

    if(nWaterBlocksToRender > 1) SetupWater();

    // Not ported to ARM64 yet (they are instruction patches inside libGTASA, ARM32 addresses only)
    if(cfg->Bind("MoreOftenPopulationUpdate", "0")->GetBool() ||
       cfg->Bind("DontRemoveVehicleBehindCamera", "0")->GetBool() ||
       cfg->Bind("DontRemovePedBehindCamera", "0")->GetBool() ||
       cfg->Bind("SpawnVehiclesInFrontOfPlayer", "0")->GetBool())
    {
        logger->Info("MoreOftenPopulationUpdate / DontRemove*BehindCamera / SpawnVehiclesInFrontOfPlayer are not available on ARM64 yet");
    }
}
#endif

extern "C" void OnModLoad()
{
    logger->SetTag("GTASA Draw Distance");
    logger->Info("Draw Distance mod loading (%s)", BYBIT("arm32", "arm64"));
    pGTASA = aml->GetLib("libGTASA.so");

    pNearClipOverride = cfg->Bind("NearClip", "0.1");
    pDrawDistanceOverride = cfg->Bind("DrawDistance", "800.0");
    nStreamingMemoryOverride = cfg->Bind("PreferredStreamingMemMB", "1024")->GetInt() * 1024 * 1024;
    nWaterBlocksToRender = (unsigned int)cfg->Bind("WaterBlocksToRender", "384")->GetInt();
    pStreamingDistanceScale = cfg->Bind("StreamingDistanceScale", "1.0");

    SetupGame();

    sautils = (ISAUtils*)GetInterface("SAUtils");
    if(sautils != nullptr)
    {
        sautils->AddSliderItem(Display, "Real Draw Distance", pDrawDistanceOverride->GetInt(), 200, 4000, RealDrawDistanceChanged, RealDrawDistanceDraw);
        sautils->AddSliderItem(Display, "Streaming Distance Scale", 100 * pStreamingDistanceScale->GetFloat(), 100 * 0.25f, 100 * 5.0f, StreamingDistanceChanged, StreamingDistanceDraw);
    }
}
