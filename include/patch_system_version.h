#pragma once
#include <switch.h>

/* After NS commits a receive, lower any higher firmware requirement on its exact Patch records. */
Result labAdjustPatchSystemVersion(u64 application_id, const NcmContentMetaKey *keys,
                                  unsigned count, unsigned *adjusted);
