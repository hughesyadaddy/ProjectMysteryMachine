// Asset load hooks stub (shard s3_asset_widen replaces this).
#include "iAssetHooks.h"
#include "iAssetWiden.h"

void* iAssetHookLoaded(unsigned int assetType, void* data, unsigned int size, unsigned int* outSize)
{
    return iAssetWidenAsset(assetType, data, size, outSize);
}