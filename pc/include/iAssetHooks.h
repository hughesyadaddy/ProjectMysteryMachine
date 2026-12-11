// Asset load hooks (shard s3_asset_widen): where the packer meets the
// widening layer (pc/include/iAssetWiden.h).
//
// Two ways in, both identity on a 32-bit host:
//
//   * iAssetHooksInstall(handlers): the preferred one. zAssetStartup
//     (src/Game/zAssetTypes.cpp) hands the game's st_PACKER_ASSETTYPE table
//     here under PC_PORT, before xSTStartup sees it. The widened types get a
//     readXForm/assetUnloaded pair that runs the game's own handler on the
//     widened copy and frees the copy when it is no longer referenced.
//   * iAssetHookLoaded(...): a direct call for a loader that does not go
//     through the handler table. The returned copy is the asset's memory
//     until iAssetHookUnloaded() is called with it.
#ifndef PC_IASSETHOOKS_H
#define PC_IASSETHOOKS_H
#ifdef __cplusplus
extern "C" {
#endif

// Wraps the widened types in the game's handler table (an array of
// st_PACKER_ASSETTYPE ended by typetag 0). Safe to call more than once; does
// nothing on a 32-bit host or with NO100F_WIDEN=0 in the environment.
void iAssetHooksInstall(void* handlers);

// Called by an asset loader after an asset's data is in memory (and in host
// byte order); returns the data the game should use (see iAssetWidenAsset).
void* iAssetHookLoaded(unsigned int assetType, void* data, unsigned int size, unsigned int* outSize);

// Releases what iAssetHookLoaded returned, if it was a widened copy.
void iAssetHookUnloaded(void* data);

// ---- Widening layer extras (implemented in iAssetWiden.cpp) ----

// Like iAssetWidenAsset, but NULL when no copy was made; *reason (may be NULL)
// gets a static string saying why ("" when nothing is wrong: the type or this
// asset's subtype needs no copy).
void* iAssetWidenCopy(unsigned int assetType, const void* data, unsigned int size,
                      unsigned int* outSize, const char** reason);

// Frees a copy made by iAssetWidenCopy/iAssetWidenAsset (ignores anything else).
void iAssetWidenFree(void* copy);

// Nonzero when p is a live widened copy.
int iAssetWidenIsCopy(const void* p);

// Live copies, their bytes, and the most bytes there have been.
void iAssetWidenStats(unsigned int* live, unsigned int* bytes, unsigned int* peakBytes);

// Where copies come from (default malloc/free). A 64-bit host that keeps asset
// pointers in 32-bit fields points this at memory below 4 GB.
void iAssetWidenSetAllocator(void* (*allocFn)(unsigned long long), void (*freeFn)(void*));

#ifdef __cplusplus
}
#endif
#endif // PC_IASSETHOOKS_H
