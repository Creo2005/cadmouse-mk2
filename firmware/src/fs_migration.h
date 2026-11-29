#pragma once

// One-time move of the settings from the old 64 KB filesystem to the 768 KB one
// (see fs_migration.cpp). Call once in setup() before the filesystem is mounted.
namespace fs_migration {
    void run();
}
