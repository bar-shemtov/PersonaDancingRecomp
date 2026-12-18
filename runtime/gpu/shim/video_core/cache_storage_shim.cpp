// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: the persistent pipeline cache (miniz archive) is disabled in the spike; the database
// never opens, so the pipeline cache compiles every shader at run time.
#include "video_core/cache_storage.h"

namespace Storage {
void DataBase::Open() {
    opened = false;
}
void DataBase::Close() {}
void DataBase::FinishPreload() {}
bool DataBase::Save(BlobType, const std::string&, std::vector<u8>&&) {
    return false;
}
bool DataBase::Save(BlobType, const std::string&, std::vector<u32>&&) {
    return false;
}
void DataBase::Load(BlobType, const std::string&, std::vector<u8>& data) {
    data.clear();
}
void DataBase::Load(BlobType, const std::string&, std::vector<u32>& data) {
    data.clear();
}
void DataBase::ForEachBlob(BlobType, const std::function<void(std::vector<u8>&& data)>&) {}
} // namespace Storage
