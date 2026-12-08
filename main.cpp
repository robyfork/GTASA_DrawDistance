#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#include "isautils.h"
ISAUtils* sautils = nullptr;

#ifdef __aarch64__
    #define THUMB_ADDRESS(_address)   (_address)
#else
    #define THUMB_ADDRESS(_address)   ((_address) | 1)
#endif

MYMODCFG(net.rusjj.gtasa.drawdistance, GTA:SA Draw Distance, 1.1, RusJJ)
NEEDGAME(com.rockstargames.gtasa)
BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.aml, 1.0)
END_DEPLIST()


/* ---- Offsets inside libGTASA.so ----
 * ARM32 values are from the original mod. ARM64 values are 0 = NOT FILLED YET:
 * they must be looked up in the arm64-v8a libGTASA.so (same game version as the APK).
 * A feature whose offset is 0 is skipped (with a log line) instead of crashing the game. */
#ifdef __aarch64__
    #define OFF_GetAspectRatio        0x0
    #define OFF_StreamingMemAvail     0x0
    #define OFF_gMobileMenu           0x0
    #define OFF_BlocksOutsideWorldX   0x0
    #define OFF_BlocksOutsideWorldY   0x0
    #define OFF_WaterBlockPatch       0x0
    #define OFF_WaterBlockResume      0x0
    #define OFF_PLT_RwCameraSetNear   0x0
    #define OFF_PLT_RwCameraSetFar    0x0
    #define OFF_PLT_CameraCreate      0x0
    #define OFF_PLT_CameraProcess     0x0
    #define OFF_PLT_CStreamingUpdate  0x0
    #define OFF_PopulationUpdateByte  0x0
    #define OFF_CarsBehind_From       0x0
    #define OFF_CarsBehind_To         0x0
    #define OFF_PedsBehind_From       0x0
    #define OFF_PedsBehind_To         0x0
    #define OFF_SpawnFront_From       0x0
    #define OFF_SpawnFront_To         0x0
    #define OFF_SpawnFront_Byte       0x0
    // CCam float offsets scaled in CameraProcess (236/240 on ARM32; pointers grew, so re-check!)
    #define CAM_RANGE_OFF_A           236
    #define CAM_RANGE_OFF_B           240
#else
    #define OFF_GetAspectRatio        0x18E984
    #define OFF_StreamingMemAvail     0x685FA0
    #define OFF_gMobileMenu           0x6E006C
    #define OFF_BlocksOutsideWorldX   0x6777C4
    #define OFF_BlocksOutsideWorldY   0xA1C05C
    #define OFF_WaterBlockPatch       0x59868C
    #define OFF_WaterBlockResume      0x598694
    #define OFF_PLT_RwCameraSetNear   0x670C9C
    #define OFF_PLT_RwCameraSetFar    0x6740CC
    #define OFF_PLT_CameraCreate      0x675174
    #define OFF_PLT_CameraProcess     0x6717BC
    #define OFF_PLT_CStreamingUpdate  0x673898
    #define OFF_PopulationUpdateByte  0x3F40C0
    #define OFF_CarsBehind_From       0x2EC660
    #define OFF_CarsBehind_To         0x2EC6D6
    #define OFF_PedsBehind_From       0x4CE4EA
    #define OFF_PedsBehind_To         0x4CE55C
    #define OFF_SpawnFront_From       0x2E864E
    #define OFF_SpawnFront_To         0x2E8670
    #define OFF_SpawnFront_Byte       0x2E866F
    #define CAM_RANGE_OFF_A           236
    #define CAM_RANGE_OFF_B           240
#endif
#define HAS(_o) ((_o) != 0)

/* Saves */
uintptr_t pGTASA = 0;
unsigned int nStreamingMemoryOverride;
unsigned int nWaterBlocksToRender = 0;
uintptr_t pointerWaterBlocksToRender = 0;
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
void* gMobileMenu;
float* CameraRangeMinX;
float* CameraRangeMaxX;
float* CameraRangeMinY;
float* CameraRangeMaxY;

/* Realloc */
int16_t* pBlocksToBeRenderedOutsideWorldX;
int16_t* pBlocksToBeRenderedOutsideWorldY;

/* Functions Pointers */
typedef float (*RetFloatFn)();

DECL_HOOK(void*, RwCameraSetNearClipPlane, void* self, float a1)
{
    if(self == maincamera && pNearClipOverride->GetFloat() > 0.0f)
    {
        return RwCameraSetNearClipPlane(self, pNearClipOverride->GetFloat());
    }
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

DECL_HOOK(void*, CameraProcess, uintptr_t self)
{
    fAspectRatioScaler = fRealAspectRatio * 0.75 * pStreamingDistanceScale->GetFloat(); // AspectRatio / 4:3
    
    void* ret = CameraProcess(self);
    *(float*)(self + CAM_RANGE_OFF_A) *= fAspectRatioScaler;
    *(float*)(self + CAM_RANGE_OFF_B) *= fAspectRatioScaler;
    return ret;
}

DECL_HOOK(void*, CStreamingUpdate, void* self)
{
    if(*streamingMemoryAvailable < nStreamingMemoryOverride)
        *streamingMemoryAvailable = nStreamingMemoryOverride;
    return CStreamingUpdate(self);
}

// SAUtils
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

#ifdef __aarch64__
// TODO(arm64): the water-block patch is hand-written Thumb asm on ARM32. On ARM64 it has to be
// rewritten against the real arm64 instructions at OFF_WaterBlockPatch (needs the arm64 libGTASA.so).
// Until then the "WaterBlocksToRender" feature is disabled on ARM64.
// Absolute jump: LDR X17, #8 ; BR X17 ; .quad newAddress   (16 bytes)
void CodeRedirect(uintptr_t address, uintptr_t newAddress)
{
    char code[16];
    *(uint32_t*)(code + 0) = 0x58000051; // LDR X17, #8
    *(uint32_t*)(code + 4) = 0xD61F0220; // BR  X17
    *(uint64_t*)(code + 8) = (uint64_t)newAddress;
    aml->Write(address, (uintptr_t)code, sizeof(code));
}
#else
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

#endif

DECL_HOOK(void, emu_SetWater, bool set)
{
    emu_SetWater(set);
    if(set)
    {
        //*CameraRangeMinX *= flDontGetCfgValueEveryTick;
        *CameraRangeMaxX *= flDontGetCfgValueEveryTick;
        //*CameraRangeMinY *= flDontGetCfgValueEveryTick;
        *CameraRangeMaxY *= flDontGetCfgValueEveryTick;
    }
}

extern "C" void OnModLoad()
{
    logger->SetTag("GTASA Draw Distance");
    pGTASA = aml->GetLib("libGTASA.so");

    pNearClipOverride = cfg->Bind("NearClip", "0.1");
    pDrawDistanceOverride = cfg->Bind("DrawDistance", "800.0");
    nStreamingMemoryOverride = cfg->Bind("PreferredStreamingMemMB", "1024")->GetInt() * 1024 * 1024;
    nWaterBlocksToRender = (unsigned int)cfg->Bind("WaterBlocksToRender", "384")->GetInt();
    pStreamingDistanceScale = cfg->Bind("StreamingDistanceScale", "1.0");

    if(HAS(OFF_GetAspectRatio)) fRealAspectRatio = ((RetFloatFn)(pGTASA + OFF_GetAspectRatio))();
    else { logger->Error("arm64 offsets not filled in, aborting"); return; }
    if(fRealAspectRatio < 1.0f) fRealAspectRatio = 1.0f / fRealAspectRatio;
    streamingMemoryAvailable = (int*)(pGTASA + OFF_StreamingMemAvail);

    gMobileMenu = (void*)(pGTASA + OFF_gMobileMenu);

#ifdef __aarch64__
    if(false) // water-block patch not ported to ARM64 yet (see TODO above)
#else
    if(nWaterBlocksToRender > 1)
#endif
    {
        if(nWaterBlocksToRender > 70) // Default value is 0-69 (70) so don`t override if not necessary
        {
            pBlocksToBeRenderedOutsideWorldX = new int16_t[nWaterBlocksToRender];
            aml->Write(pGTASA + OFF_BlocksOutsideWorldX, (uintptr_t)&pBlocksToBeRenderedOutsideWorldX, sizeof(void*));

            pBlocksToBeRenderedOutsideWorldY = new int16_t[nWaterBlocksToRender];
            aml->Write(pGTASA + OFF_BlocksOutsideWorldY, (uintptr_t)&pBlocksToBeRenderedOutsideWorldY, sizeof(void*));
        }
        --nWaterBlocksToRender;
        #ifndef __aarch64__
        pointerWaterBlocksToRender = (pGTASA + OFF_WaterBlockResume) | 1;
        CodeRedirect(pGTASA + OFF_WaterBlockPatch, (uintptr_t)&HitWaterBlock_JMP, true);
#endif
        // From FLA
    }

    if(HAS(OFF_PLT_RwCameraSetNear)) HOOKPLT(RwCameraSetNearClipPlane, pGTASA + OFF_PLT_RwCameraSetNear);
    if(HAS(OFF_PLT_RwCameraSetFar)) HOOKPLT(RwCameraSetFarClipPlane, pGTASA + OFF_PLT_RwCameraSetFar);

    if(HAS(OFF_PLT_CameraCreate)) HOOKPLT(CameraCreate, pGTASA + OFF_PLT_CameraCreate);
    if(HAS(OFF_PLT_CameraProcess)) HOOKPLT(CameraProcess, pGTASA + OFF_PLT_CameraProcess);

    if(HAS(OFF_PLT_CStreamingUpdate)) HOOKPLT(CStreamingUpdate, pGTASA + OFF_PLT_CStreamingUpdate);

    if(cfg->Bind("MoreOftenPopulationUpdate", "1")->GetBool())
    {
        if(HAS(OFF_PopulationUpdateByte)) {
        aml->Unprot(pGTASA + OFF_PopulationUpdateByte, sizeof(char));
        *(char*)(pGTASA + OFF_PopulationUpdateByte) = 2; }
    }
    
    // Do not delete vehicles behind the player camera
    bool bRemoveCarsBehind = cfg->Bind("DontRemoveVehicleBehindCamera", "1")->GetBool();
    if(bRemoveCarsBehind)
    {
        if(HAS(OFF_CarsBehind_From)) aml->PlaceJMP(pGTASA + OFF_CarsBehind_From, pGTASA + OFF_CarsBehind_To);
    }
    
    // Do not delete peds behind the player camera
    if(cfg->Bind("DontRemovePedBehindCamera", "1")->GetBool())
    {
        if(HAS(OFF_PedsBehind_From)) aml->PlaceJMP(pGTASA + OFF_PedsBehind_From, pGTASA + OFF_PedsBehind_To);
    }

    if(cfg->Bind("SpawnVehiclesInFrontOfPlayer", "1")->GetBool())
    {
        if(bRemoveCarsBehind) // They are already spawning!
        {
            //aml->Unprot(pGTASA + 0x2E866F, sizeof(char));
            //*(char*)(pGTASA + 0x2E866F) = 0xDB;
        }
        else
        {
            if(HAS(OFF_SpawnFront_From)) aml->PlaceJMP(pGTASA + OFF_SpawnFront_From, pGTASA + OFF_SpawnFront_To);
        }
    }
    else
    {
        if(bRemoveCarsBehind) // Huh?
        {
            if(HAS(OFF_SpawnFront_Byte)) {
            aml->Unprot(pGTASA + OFF_SpawnFront_Byte, sizeof(char));
            *(char*)(pGTASA + OFF_SpawnFront_Byte) = 0xDB; }
        }
    }

    /* Unstable + Useless */
    //pHiWaterDistanceScale = cfg->Bind("HighWaterDistanceScale", 1.0f);
    //flDontGetCfgValueEveryTick = pHiWaterDistanceScale->GetFloat();
    //CameraRangeMinX = (float*)(pGTASA + 0xA1DC8C);
    //CameraRangeMaxX = (float*)(pGTASA + 0xA1DC90);
    //CameraRangeMinY = (float*)(pGTASA + 0xA1DC94);
    //CameraRangeMaxY = (float*)(pGTASA + 0xA1DC98);
    //HOOKPLT(emu_SetWater, pGTASA + 0x673530);

    sautils = (ISAUtils*)GetInterface("SAUtils");
    if(sautils != nullptr)
    {
        sautils->AddSliderItem(Display, "Real Draw Distance", pDrawDistanceOverride->GetInt(), 200, 4000, RealDrawDistanceChanged, RealDrawDistanceDraw);
        sautils->AddSliderItem(Display, "Streaming Distance Scale", 100 * pStreamingDistanceScale->GetFloat(), 100 * 0.25f, 100 * 5.0f, StreamingDistanceChanged, StreamingDistanceDraw);
        //sautils->AddSliderItem(Display, "Detailed Water Draw Distance", 100 * pHiWaterDistanceScale->GetFloat(), 0, 100 * 5.0f, HiWaterDistanceChanged, HiWaterDistanceDraw);
    }
}