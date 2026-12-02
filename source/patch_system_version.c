#include "patch_system_version.h"
#include "delivery_wire.h"
#include "lab_log.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(NcmContentMetaHeader) == 8, "Installed metadata header size");
_Static_assert(sizeof(NcmPatchMetaExtendedHeader) == 24, "Patch extended header size");
_Static_assert(offsetof(NcmPatchMetaExtendedHeader, required_system_version) == 8, "Patch firmware requirement offset");
_Static_assert(sizeof(NcmContentInfo) == 24 && sizeof(NcmContentMetaInfo) == 16, "Installed metadata entry sizes");

static Result badInput(void) {
    return MAKERESULT(Module_Libnx, LibnxError_BadInput);
}

static Result locateInstalledPatches(u64 application_id, const NcmContentMetaKey *keys,
                                     unsigned count, NcmStorageId *storage) {
    enum { PageSize = 32, MaxEntries = 2048 };
    for (s32 index = 0; index <= MaxEntries; index += PageSize) {
        NsApplicationContentMetaStatus entries[PageSize];
        s32 written = 0;
        Result rc = nsListApplicationContentMetaStatus(application_id, index, entries, PageSize, &written);
        labLogResult("NS list installed content after commit", rc);
        if (R_FAILED(rc)) return rc;
        if (written < 0 || written > PageSize || index + written > MaxEntries) return badInput();
        labLogBytes("Installed content meta status", entries, (size_t)written * sizeof(*entries));
        for (s32 i = 0; i < written; i++) {
            const NsApplicationContentMetaStatus *entry = &entries[i];
            if (entry->meta_type != NcmContentMetaType_Patch ||
                (entry->storageID != NcmStorageId_BuiltInUser && entry->storageID != NcmStorageId_SdCard))
                continue;
            for (unsigned j = 0; j < count; j++) {
                if (entry->application_id != keys[j].id || entry->version != keys[j].version) continue;
                if (storage[j] && storage[j] != entry->storageID) {
                    labLog("Patch version appears in multiple writable content databases");
                    return badInput();
                }
                storage[j] = entry->storageID;
            }
        }
        if (written < PageSize) {
            for (unsigned i = 0; i < count; i++) {
                if (storage[i]) continue;
                labLog("Exact received Patch key not listed on writable game storage: %016llx version=%08x",
                       (unsigned long long)keys[i].id, keys[i].version);
                return badInput();
            }
            return 0;
        }
    }
    return badInput();
}

static Result replaceRequirement(NcmContentMetaDatabase *db, const NcmContentMetaKey *key,
                                 u64 application_id, u32 original, u32 installed) {
    enum { MaxRecordSize = 4 * 1024 * 1024 };
    const size_t minimum = sizeof(NcmContentMetaHeader) + sizeof(NcmPatchMetaExtendedHeader);
    const size_t offset = sizeof(NcmContentMetaHeader) + offsetof(NcmPatchMetaExtendedHeader, required_system_version);
    u64 size = 0;
    Result rc = ncmContentMetaDatabaseGetSize(db, &size, key);
    labLogResult("NCM get installed Patch metadata size", rc);
    if (R_FAILED(rc)) return rc;
    if (size < minimum || size > MaxRecordSize) return badInput();

    u8 *record = malloc((size_t)size);
    if (!record) return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    u64 read_size = 0;
    rc = ncmContentMetaDatabaseGet(db, key, &read_size, record, size);
    labLogResult("NCM read installed Patch metadata", rc);
    if (R_SUCCEEDED(rc) && read_size != size) rc = badInput();
    if (R_SUCCEEDED(rc)) {
        NcmContentMetaHeader header;
        memcpy(&header, record, sizeof(header));
        const size_t entries_end = sizeof(header) + header.extended_header_size +
            (size_t)header.content_count * sizeof(NcmContentInfo) +
            (size_t)header.content_meta_count * sizeof(NcmContentMetaInfo);
        if (header.extended_header_size < sizeof(NcmPatchMetaExtendedHeader) ||
            entries_end > size || labReadLe64(record + sizeof(header)) != application_id ||
            labReadLe32(record + offset) != original) {
            labLog("Installed Patch metadata did not match the Patch owner, layout or NCM version query");
            rc = badInput();
        }
    }
    if (R_SUCCEEDED(rc)) {
        memcpy(record + offset, &installed, sizeof(installed));
        rc = ncmContentMetaDatabaseSet(db, key, record, size);
        labLogResult("NCM set installed Patch firmware requirement", rc);
        if (R_SUCCEEDED(rc)) {
            rc = ncmContentMetaDatabaseCommit(db);
            labLogResult("NCM commit installed Patch metadata", rc);
            if (R_SUCCEEDED(rc)) {
                u32 readback = 0;
                rc = ncmContentMetaDatabaseGetRequiredSystemVersion(db, &readback, key);
                labLogResult("NCM verify installed Patch firmware requirement", rc);
                if (R_SUCCEEDED(rc) && readback != installed) {
                    labLog("Patch firmware requirement readback=%08x expected=%08x", readback, installed);
                    rc = badInput();
                }
            }
            if (R_FAILED(rc)) {
                memcpy(record + offset, &original, sizeof(original));
                Result restore = ncmContentMetaDatabaseSet(db, key, record, size);
                labLogResult("NCM restore original Patch metadata", restore);
                if (R_SUCCEEDED(restore)) {
                    restore = ncmContentMetaDatabaseCommit(db);
                    labLogResult("NCM commit restored Patch metadata", restore);
                }
            }
        }
    }
    free(record);
    return rc;
}

Result labAdjustPatchSystemVersion(u64 application_id, const NcmContentMetaKey *keys,
                                  unsigned count, unsigned *adjusted) {
    if (!adjusted) return badInput();
    *adjusted = 0;
    if (!labValidatePatchKeys(keys, count, application_id)) return badInput();

    NcmStorageId storage[LabDeliveryMaxKeys] = {0};
    Result rc = locateInstalledPatches(application_id, keys, count, storage);
    if (R_FAILED(rc)) return rc;

    NsSystemDeliveryInfo system = {0};
    rc = nsGetSystemDeliveryInfo(&system);
    labLogResult("NS read installed system update version", rc);
    if (R_FAILED(rc)) return rc;
    const u32 installed = system.data.system_update_version;
    if (!installed) return badInput();

    rc = ncmInitialize();
    labLogResult("Initialize NCM for Patch firmware requirement", rc);
    if (R_FAILED(rc)) return rc;
    for (unsigned i = 0; i < count && R_SUCCEEDED(rc); i++) {
        NcmContentMetaDatabase db = {0};
        rc = ncmOpenContentMetaDatabase(&db, storage[i]);
        labLogResult("NCM open installed game's content meta database", rc);
        if (R_FAILED(rc)) break;
        u32 required = 0;
        rc = ncmContentMetaDatabaseGetRequiredSystemVersion(&db, &required, &keys[i]);
        labLogResult("NCM read installed Patch firmware requirement", rc);
        if (R_SUCCEEDED(rc)) {
            labLog("Patch %016llx version=%08x storage=%u required_system=%08x installed_system=%08x",
                   (unsigned long long)keys[i].id, keys[i].version, (unsigned)storage[i], required, installed);
            if (required > installed) {
                rc = replaceRequirement(&db, &keys[i], application_id, required, installed);
                if (R_SUCCEEDED(rc)) ++*adjusted;
            }
        }
        ncmContentMetaDatabaseClose(&db);
    }
    ncmExit();
    return rc;
}
