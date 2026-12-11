// Asset load hooks (shard s3_asset_widen): where the pack loader calls the
// widening layer. Stub interface, Wave 0.
#ifndef PC_IASSETHOOKS_H
#define PC_IASSETHOOKS_H
#ifdef __cplusplus
extern "C" {
#endif
// Called by the asset loader after an asset's data is in memory; returns the
// data the game should use (see iAssetWidenAsset).
void* iAssetHookLoaded(unsigned int assetType, void* data, unsigned int size, unsigned int* outSize);
#ifdef __cplusplus
}
#endif
#endif // PC_IASSETHOOKS_H