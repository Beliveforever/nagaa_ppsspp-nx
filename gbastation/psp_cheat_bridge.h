// Copyright (c) 2012- PPSSPP Project.
#pragma once

#ifdef WOPLAY_SWITCH_MODULE
namespace WoPSP {
bool CheatsEnabled();
const char *CheatDiscId();
bool LegacyIni();
bool IniCode(int index);
bool ToggleMaster();
bool ToggleDatabaseCode(int index);
}
#elif defined(_WIN32)
#ifdef __LIBRETRO__
namespace WoPSP {
#define WO_PSP_API __declspec(dllexport)
#else
#define WO_PSP_API __declspec(dllimport)
#endif
extern "C" {
WO_PSP_API void wo_psp_local_codes(const char *codes);
WO_PSP_API void wo_psp_allow_cheats(int allowed);
WO_PSP_API const char *wo_psp_cheat_disc();
WO_PSP_API int wo_psp_legacy_ini();
WO_PSP_API int wo_psp_ini_code(int index);
WO_PSP_API int wo_psp_master();
WO_PSP_API int wo_psp_toggle_master();
WO_PSP_API int wo_psp_code_count();
WO_PSP_API const char *wo_psp_code_at(int index, int *enabled);
WO_PSP_API int wo_psp_toggle_code(int index);
}
#ifdef __LIBRETRO__
}
#endif
#undef WO_PSP_API
#endif
