/* Fallback Steamworks API stub for offline/sandboxed arm64 builds.
 * Matches the install-name and ABI symbols of Steam's arm64 libsteam_api.dylib.
 * Never overwrites a real libsteam_api.dylib if one is already placed in bin/.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define STEAM_EXPORT __attribute__((visibility("default")))

STEAM_EXPORT void *g_pSteamClientGameServer = NULL;

STEAM_EXPORT int32_t GetHSteamPipe(void) { return 0; }
STEAM_EXPORT int32_t GetHSteamUser(void) { return 0; }
STEAM_EXPORT int32_t SteamAPI_GetHSteamPipe(void) { return 0; }
STEAM_EXPORT int32_t SteamAPI_GetHSteamUser(void) { return 0; }
STEAM_EXPORT const char *SteamAPI_GetSteamInstallPath(void) { return ""; }
STEAM_EXPORT bool SteamAPI_Init(void) { return false; }
STEAM_EXPORT bool SteamAPI_InitSafe(void) { return false; }
STEAM_EXPORT bool SteamAPI_IsSteamRunning(void) { return false; }
STEAM_EXPORT void SteamAPI_RegisterCallResult(void *pCallback, uint64_t hAPICall) { (void)pCallback; (void)hAPICall; }
STEAM_EXPORT void SteamAPI_RegisterCallback(void *pCallback, int iCallback) { (void)pCallback; (void)iCallback; }
STEAM_EXPORT bool SteamAPI_RestartAppIfNecessary(uint32_t unOwnAppID) { (void)unOwnAppID; return false; }
STEAM_EXPORT void SteamAPI_RunCallbacks(void) {}
STEAM_EXPORT void SteamAPI_SetBreakpadAppID(uint32_t unAppID) { (void)unAppID; }
STEAM_EXPORT void SteamAPI_SetMiniDumpComment(const char *pchMsg) { (void)pchMsg; }
STEAM_EXPORT void SteamAPI_SetTryCatchCallbacks(bool bTryCatchCallbacks) { (void)bTryCatchCallbacks; }
STEAM_EXPORT void SteamAPI_Shutdown(void) {}
STEAM_EXPORT void SteamAPI_UnregisterCallResult(void *pCallback, uint64_t hAPICall) { (void)pCallback; (void)hAPICall; }
STEAM_EXPORT void SteamAPI_UnregisterCallback(void *pCallback) { (void)pCallback; }
STEAM_EXPORT void SteamAPI_UseBreakpadCrashHandler(
    const char *pchVersion, const char *pchDate, const char *pchTime,
    bool bFullMemoryDumps, void *pvContext, void *pfnPreMinidumpCallback) {
  (void)pchVersion; (void)pchDate; (void)pchTime;
  (void)bFullMemoryDumps; (void)pvContext; (void)pfnPreMinidumpCallback;
}
STEAM_EXPORT void SteamAPI_WriteMiniDump(uint32_t uCode, void *pvExceptionInfo, uint32_t uBuildID) {
  (void)uCode; (void)pvExceptionInfo; (void)uBuildID;
}
STEAM_EXPORT void *SteamClient(void) { return NULL; }
STEAM_EXPORT bool SteamGameServer_BSecure(void) { return false; }
STEAM_EXPORT int32_t SteamGameServer_GetHSteamPipe(void) { return 0; }
STEAM_EXPORT int32_t SteamGameServer_GetHSteamUser(void) { return 0; }
STEAM_EXPORT uint32_t SteamGameServer_GetIPCCallCount(void) { return 0; }
STEAM_EXPORT uint64_t SteamGameServer_GetSteamID(void) { return 0; }
STEAM_EXPORT bool SteamGameServer_InitSafe(
    uint32_t unIP, uint16_t usSteamPort, uint16_t usGamePort, uint16_t usQueryPort,
    int eServerMode, const char *pchVersionString) {
  (void)unIP; (void)usSteamPort; (void)usGamePort; (void)usQueryPort;
  (void)eServerMode; (void)pchVersionString;
  return false;
}
STEAM_EXPORT void SteamGameServer_RunCallbacks(void) {}
STEAM_EXPORT void SteamGameServer_Shutdown(void) {}

STEAM_EXPORT void *SteamInternal_ContextInit(void *pContextInitData) {
  (void)pContextInitData;
  return NULL;
}
STEAM_EXPORT void *SteamInternal_CreateInterface(const char *ver) {
  (void)ver;
  return NULL;
}
STEAM_EXPORT void *SteamInternal_FindOrCreateUserInterface(int32_t hSteamUser, const char *pszVersion) {
  (void)hSteamUser; (void)pszVersion;
  return NULL;
}
STEAM_EXPORT void *SteamInternal_FindOrCreateGameServerInterface(int32_t hSteamUser, const char *pszVersion) {
  (void)hSteamUser; (void)pszVersion;
  return NULL;
}
STEAM_EXPORT int SteamInternal_GameServer_Init(
    uint32_t unIP, uint16_t usPort, uint16_t usGamePort, uint16_t usQueryPort,
    int eServerMode, const char *pchVersionString) {
  (void)unIP; (void)usPort; (void)usGamePort; (void)usQueryPort;
  (void)eServerMode; (void)pchVersionString;
  return 0;
}
