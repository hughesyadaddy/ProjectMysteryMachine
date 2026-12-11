// Asset widening (shard s3_asset_widen). Frozen interface, Wave 0.
//
// GameCube asset data stores pointers as 32-bit fields (iPtr32). On a 32-bit
// host the game uses those structs in place. On a 64-bit host (Quest arm64,
// Windows x64) each asset type with pointer fields is copied into its native,
// pointer-widened layout before the game sees it.
//
// On 32-bit hosts every function is an identity no-op.
#ifndef PC_IASSETWIDEN_H
#define PC_IASSETWIDEN_H

#ifdef __cplusplus
extern "C" {
#endif

// Called once at startup, before any pack/asset is loaded.
void iAssetWidenInit(void);

// Nonzero when assets of this type (FourCC, e.g. 'MODL') need widening on
// this host.
int iAssetWidenType(unsigned int assetType);

// Widen one loaded asset. Returns the data the game should use: `data` itself
// when no widening is needed, otherwise a new heap block owned by the widening
// layer. *outSize (may be NULL) receives the size of the returned data.
void* iAssetWidenAsset(unsigned int assetType, void* data, unsigned int size, unsigned int* outSize);

#ifdef __cplusplus
}
#endif

#endif // PC_IASSETWIDEN_H
