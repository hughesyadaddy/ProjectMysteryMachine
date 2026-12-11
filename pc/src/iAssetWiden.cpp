// Asset widening stub (shard s3_asset_widen replaces this). Identity on every
// host until the widening tables land.
#include "iAssetWiden.h"

void iAssetWidenInit(void)
{
}

int iAssetWidenType(unsigned int assetType)
{
    (void)assetType;
    return 0;
}

void* iAssetWidenAsset(unsigned int assetType, void* data, unsigned int size, unsigned int* outSize)
{
    (void)assetType;
    if (outSize)
        *outSize = size;
    return data;
}
