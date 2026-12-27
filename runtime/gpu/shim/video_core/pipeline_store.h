// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: the file behind the pipeline cache (docs/dev/pipeline-cache.md). One append-only file per
// game holds every translated shader and every pipeline description of earlier runs, in the order in
// which the renderer met them, so the next start can build the pipelines before they are drawn.
//
// The file starts with a magic number and an identity (the renderer's sources and the graphics
// device); with any other identity it is started again. Each record carries a hash. Reading stops at
// the first damaged or cut-off record and the file is cut there, so an interrupted write costs the
// last records only. No dependencies on Vulkan or on the emulator: tools/pipeline_store_test.cpp.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Storage {

class PipelineStore {
public:
    struct Record {
        uint32_t type;
        std::string name;
        std::vector<uint8_t> data;
    };

    PipelineStore() = default;
    ~PipelineStore();
    PipelineStore(const PipelineStore&) = delete;
    PipelineStore& operator=(const PipelineStore&) = delete;

    /// Reads the file, creating it if needed. `seed`, if not empty, is a file of the same format that
    /// is copied when it has more records for this identity than `path`. False: no store in this run (the reason
    /// is in Note()).
    bool Open(const std::filesystem::path& path, std::string_view identity,
              const std::filesystem::path& seed = {});
    /// Writes what is queued and closes the file.
    void Close();
    /// Drops every record and starts the file again: its contents turned out to be unusable.
    void Reset();
    /// Queues a record for the writer thread. A name that the store has already is not written again.
    bool Append(uint32_t type, std::string name, std::vector<uint8_t>&& data);

    const std::vector<Record>& Records() const {
        return records;
    }
    const Record* Find(uint32_t type, const std::string& name) const;
    /// Frees the contents of the records that were read; the names stay known.
    void ForgetContents();

    bool IsOpen() const {
        return fd >= 0;
    }
    const std::string& Note() const {
        return note;
    }

private:
    bool Parse(const std::vector<uint8_t>& bytes, std::string_view identity, size_t& valid_end);
    bool UseSeed(const std::filesystem::path& seed);
    bool WriteHeader();
    void WriterLoop();

    int fd{-1};
    bool read_only{};
    std::string identity;
    std::string note;
    std::vector<Record> records;
    std::unordered_map<std::string, size_t> index; // type and name -> position in records

    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::vector<uint8_t>> queue;
    bool stopping{};
    std::thread writer;
};

/// Where the pipeline cache of this run is; an empty path means none. Set before the renderer starts.
void SetPipelineStorePath(std::filesystem::path path, std::filesystem::path seed);
bool OpenPipelineStore(PipelineStore& store, std::string_view identity);

} // namespace Storage
