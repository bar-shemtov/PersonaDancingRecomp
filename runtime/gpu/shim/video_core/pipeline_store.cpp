// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/pipeline_store.h"

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Storage {

namespace {

constexpr char Magic[8] = {'P', 'S', '4', 'P', 'I', 'P', 'E', '1'};
constexpr size_t MaxFile = size_t{512} << 20;
constexpr uint32_t MaxName = 256;
constexpr uint32_t MaxIdentity = 4096;
constexpr uint32_t MaxData = 32u << 20;

struct RecordHeader {
    uint32_t type;
    uint32_t name_size;
    uint32_t data_size;
    uint32_t reserved;
    uint64_t hash; // of the fields above, the name and the data
};
static_assert(sizeof(RecordHeader) == 24);

uint64_t Hash(const void* data, size_t size, uint64_t hash = 0xcbf29ce484222325ull) {
    const auto* p = static_cast<const uint8_t*>(data);
    // FNV-1a over 8 bytes at a time with a final mix: fast enough for tens of megabytes at start,
    // and only against damage, not against an attacker.
    while (size >= 8) {
        uint64_t word;
        std::memcpy(&word, p, 8);
        hash = (hash ^ word) * 0x9e3779b97f4a7c15ull;
        hash ^= hash >> 32;
        p += 8;
        size -= 8;
    }
    while (size--) {
        hash = (hash ^ *p++) * 0x100000001b3ull;
    }
    return hash ^ (hash >> 29);
}

uint64_t RecordHash(const RecordHeader& header, const void* name, const void* data) {
    uint64_t hash = Hash(&header, offsetof(RecordHeader, hash));
    hash = Hash(name, header.name_size, hash);
    return Hash(data, header.data_size, hash);
}

std::string Key(uint32_t type, const std::string& name) {
    return std::to_string(type) + ':' + name;
}

bool ReadAll(int fd, std::vector<uint8_t>& bytes) {
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < 0 || static_cast<size_t>(st.st_size) > MaxFile) {
        return false;
    }
    bytes.resize(static_cast<size_t>(st.st_size));
    size_t done = 0;
    while (done < bytes.size()) {
        const ssize_t n = pread(fd, bytes.data() + done, bytes.size() - done, static_cast<off_t>(done));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

bool WriteAll(int fd, const std::vector<uint8_t>& bytes) {
    size_t done = 0;
    while (done < bytes.size()) {
        const ssize_t n = write(fd, bytes.data() + done, bytes.size() - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

} // namespace

PipelineStore::~PipelineStore() {
    Close();
}

bool PipelineStore::Parse(const std::vector<uint8_t>& bytes, std::string_view expected,
                          size_t& valid_end) {
    records.clear();
    index.clear();
    valid_end = 0;
    size_t at = sizeof(Magic) + sizeof(uint32_t);
    if (bytes.size() < at || std::memcmp(bytes.data(), Magic, sizeof(Magic)) != 0) {
        return false;
    }
    uint32_t identity_size;
    std::memcpy(&identity_size, bytes.data() + sizeof(Magic), sizeof(identity_size));
    if (identity_size != expected.size() || bytes.size() - at < identity_size ||
        std::memcmp(bytes.data() + at, expected.data(), identity_size) != 0) {
        return false;
    }
    at += identity_size;
    valid_end = at;
    while (bytes.size() - at >= sizeof(RecordHeader)) {
        RecordHeader header;
        std::memcpy(&header, bytes.data() + at, sizeof(header));
        const size_t rest = bytes.size() - at - sizeof(header);
        if (header.name_size == 0 || header.name_size > MaxName || header.data_size > MaxData ||
            rest < size_t{header.name_size} + header.data_size) {
            break;
        }
        const uint8_t* name = bytes.data() + at + sizeof(header);
        const uint8_t* data = name + header.name_size;
        if (RecordHash(header, name, data) != header.hash) {
            break;
        }
        Record record{header.type, std::string(reinterpret_cast<const char*>(name), header.name_size),
                      std::vector<uint8_t>(data, data + header.data_size)};
        if (index.emplace(Key(record.type, record.name), records.size()).second) {
            records.push_back(std::move(record));
        }
        at += sizeof(header) + header.name_size + header.data_size;
        valid_end = at;
    }
    return true;
}

bool PipelineStore::WriteHeader() {
    std::vector<uint8_t> bytes(sizeof(Magic) + sizeof(uint32_t) + identity.size());
    const uint32_t size = static_cast<uint32_t>(identity.size());
    std::memcpy(bytes.data(), Magic, sizeof(Magic));
    std::memcpy(bytes.data() + sizeof(Magic), &size, sizeof(size));
    std::memcpy(bytes.data() + sizeof(Magic) + sizeof(size), identity.data(), size);
    return ftruncate(fd, 0) == 0 && WriteAll(fd, bytes);
}

// The supplied cache replaces the own one when it knows more. The two cannot be merged: a shader's
// permutations are numbered in the order in which a run met them.
bool PipelineStore::UseSeed(const std::filesystem::path& seed) {
    std::vector<uint8_t> bytes;
    const int seed_fd = open(seed.c_str(), O_RDONLY | O_CLOEXEC);
    const bool readable = seed_fd >= 0 && ReadAll(seed_fd, bytes);
    if (seed_fd >= 0) {
        close(seed_fd);
    }
    if (!readable) {
        return false;
    }
    auto own_records = std::move(records);
    auto own_index = std::move(index);
    size_t valid_end = 0;
    if (!Parse(bytes, identity, valid_end) || records.size() <= own_records.size()) {
        records = std::move(own_records);
        index = std::move(own_index);
        return false;
    }
    bytes.resize(valid_end);
    if (!read_only && (ftruncate(fd, 0) != 0 || !WriteAll(fd, bytes))) {
        note = std::string("could not copy the supplied cache: ") + std::strerror(errno);
        read_only = true;
    } else {
        note = "started from the supplied cache";
    }
    return true;
}

bool PipelineStore::Open(const std::filesystem::path& path, std::string_view identity_,
                         const std::filesystem::path& seed) {
    Close();
    records.clear();
    index.clear();
    identity = identity_;
    note.clear();
    read_only = false;
    if (path.empty() || identity.empty() || identity.size() > MaxIdentity) {
        note = "no cache file for this run";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    fd = open(path.c_str(), O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) {
        note = path.string() + ": " + std::strerror(errno);
        return false;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        read_only = true; // another run of this game writes it
        note = "in use by another run; new pipelines are not saved";
    }

    std::vector<uint8_t> bytes;
    size_t valid_end = 0;
    const bool readable = ReadAll(fd, bytes);
    const bool known = readable && Parse(bytes, identity, valid_end);
    if (!seed.empty() && UseSeed(seed)) {
        if (!read_only) {
            writer = std::thread(&PipelineStore::WriterLoop, this);
        }
        return true;
    }
    if (!read_only) {
        bool ok = true;
        if (!known) {
            if (!bytes.empty()) {
                note = "made by another version or for another graphics device; started again";
            }
            ok = WriteHeader();
        } else if (valid_end < bytes.size()) {
            note = "damaged at the end; the records before it are used";
            ok = ftruncate(fd, static_cast<off_t>(valid_end)) == 0;
        }
        if (!ok) {
            note = path.string() + ": " + std::strerror(errno);
            Close();
            return false;
        }
        writer = std::thread(&PipelineStore::WriterLoop, this);
    }
    return true;
}

void PipelineStore::Close() {
    if (writer.joinable()) {
        {
            std::scoped_lock lock{mutex};
            stopping = true;
        }
        wake.notify_one();
        writer.join();
    }
    stopping = false;
    if (fd >= 0) {
        close(fd); // also releases the lock
        fd = -1;
    }
}

void PipelineStore::Reset() {
    if (fd < 0) {
        return;
    }
    if (writer.joinable()) {
        {
            std::scoped_lock lock{mutex};
            stopping = true;
        }
        wake.notify_one();
        writer.join();
    }
    stopping = false;
    records.clear();
    index.clear();
    if (read_only) {
        return;
    }
    if (!WriteHeader()) {
        note = std::string("cannot start the cache again: ") + std::strerror(errno);
        Close();
        return;
    }
    writer = std::thread(&PipelineStore::WriterLoop, this);
}

bool PipelineStore::Append(uint32_t type, std::string name, std::vector<uint8_t>&& data) {
    if (name.empty() || name.size() > MaxName || data.size() > MaxData) {
        return false;
    }
    RecordHeader header{.type = type,
                        .name_size = static_cast<uint32_t>(name.size()),
                        .data_size = static_cast<uint32_t>(data.size())};
    std::scoped_lock lock{mutex};
    if (fd < 0 || read_only || !index.emplace(Key(type, name), SIZE_MAX).second) {
        return false;
    }
    header.hash = RecordHash(header, name.data(), data.data());
    std::vector<uint8_t> bytes(sizeof(header) + name.size() + data.size());
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), name.data(), name.size());
    if (!data.empty()) {
        std::memcpy(bytes.data() + sizeof(header) + name.size(), data.data(), data.size());
    }
    queue.push_back(std::move(bytes));
    wake.notify_one();
    return true;
}

void PipelineStore::WriterLoop() {
    std::unique_lock lock{mutex};
    for (;;) {
        wake.wait(lock, [this] { return stopping || !queue.empty(); });
        if (queue.empty()) {
            return;
        }
        const std::vector<uint8_t> bytes = std::move(queue.front());
        queue.pop_front();
        lock.unlock();
        const bool ok = WriteAll(fd, bytes);
        lock.lock();
        if (!ok) {
            // A full disk, for example. A record that is cut off ends the file at the next start, so
            // nothing may follow it.
            read_only = true;
            queue.clear();
            return;
        }
    }
}

const PipelineStore::Record* PipelineStore::Find(uint32_t type, const std::string& name) const {
    const auto it = index.find(Key(type, name));
    return it == index.end() || it->second >= records.size() ? nullptr : &records[it->second];
}

void PipelineStore::ForgetContents() {
    std::scoped_lock lock{mutex};
    records.clear();
    records.shrink_to_fit();
    for (auto& [name, position] : index) {
        position = SIZE_MAX;
    }
}

namespace {
std::filesystem::path store_path;
std::filesystem::path store_seed;
} // namespace

void SetPipelineStorePath(std::filesystem::path path, std::filesystem::path seed) {
    store_path = std::move(path);
    store_seed = std::move(seed);
}

bool OpenPipelineStore(PipelineStore& store, std::string_view identity) {
    return store.Open(store_path, identity, store_seed);
}

} // namespace Storage
