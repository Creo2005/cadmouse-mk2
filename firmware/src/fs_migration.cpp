#include "fs_migration.h"

#include <LittleFS.h>

// One-time move of the settings to the larger filesystem (64 KB -> 768 KB for firmware
// updates over the serial port). The old filesystem lies at the end of flash, inside the
// last 64 KB of the new one; formatting the new one only writes its first blocks. So before
// the new filesystem is first mounted, mount the old one read-only at its old address, keep
// its (small) files in RAM, format the new one and write them back.
namespace fs_migration {
    constexpr uint32_t kOldFsAddr = 0x101EF000; // 64 KB filesystem of the earlier layout
    constexpr uint32_t kOldFsSize = 0x10000;
    extern "C" uint8_t _FS_start;

    void run()
    {
        if (reinterpret_cast<uint32_t>(&_FS_start) == kOldFsAddr) {
            return; // layout unchanged
        }
        LittleFS.setConfig(LittleFSConfig(false));
        const bool have_new = LittleFS.begin();
        LittleFS.end();
        LittleFS.setConfig(LittleFSConfig(true));
        if (have_new) {
            return; // already migrated (or freshly formatted earlier)
        }
        FS old = FS(FSImplPtr(new littlefs_impl::LittleFSImpl(reinterpret_cast<uint8_t*>(kOldFsAddr), kOldFsSize, 256, 4096, 4)));
        old.setConfig(LittleFSConfig(false));
        if (!old.begin()) {
            return; // nothing to keep: the new filesystem gets formatted as usual
        }
        struct Saved {
            char name[40];
            uint8_t data[512];
            size_t len;
        };
        static Saved files[16];
        int count = 0;
        Dir dir = old.openDir("/");
        while (dir.next() && count < 16) {
            if (!dir.isFile() || dir.fileSize() > sizeof(files[0].data)) {
                continue;
            }
            File f = dir.openFile("r");
            if (!f) {
                continue;
            }
            Saved& s = files[count];
            snprintf(s.name, sizeof(s.name), "/%s", dir.fileName().c_str());
            s.len = f.read(s.data, sizeof(s.data));
            f.close();
            ++count;
        }
        old.end();
        if (!LittleFS.format() || !LittleFS.begin()) {
            return;
        }
        for (int i = 0; i < count; ++i) {
            File f = LittleFS.open(files[i].name, "w");
            if (f) {
                f.write(files[i].data, files[i].len);
                f.close();
            }
        }
        Serial.printf("FS: moved %d file(s) to the new filesystem\n", count);
    }
} // namespace fs_migration
