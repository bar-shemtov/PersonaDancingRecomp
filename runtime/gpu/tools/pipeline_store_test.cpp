// SPDX-License-Identifier: GPL-2.0-or-later
// Unit test for the pipeline cache's file (shim/video_core/pipeline_store.h): records across runs,
// another identity, damage and cut-off ends, a second run at the same time, the supplied cache.
// Synthetic records; no GPU and no game data.
#include <cstdio>
#include <fstream>
#include <unistd.h>
#include "video_core/pipeline_store.h"

using Storage::PipelineStore;
namespace fs = std::filesystem;

namespace {
int g_fail = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                             \
            ++g_fail;                                                                              \
        }                                                                                          \
    } while (0)

std::vector<uint8_t> Bytes(size_t size, uint8_t first) {
    std::vector<uint8_t> v(size);
    for (size_t i = 0; i < size; ++i) {
        v[i] = static_cast<uint8_t>(first + i * 7);
    }
    return v;
}

void FlipByte(const fs::path& path, long from_end) {
    std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
    f.seekg(-from_end, std::ios::end);
    const char c = static_cast<char>(f.get() ^ 0x40);
    f.seekp(-from_end, std::ios::end);
    f.put(c);
}
} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("pipeline_store_test-" + std::to_string(getpid()));
    fs::create_directories(dir);
    const fs::path path = dir / "sub" / "a.bin";
    {
        PipelineStore store;
        CHECK(!store.Open({}, "id"));
        CHECK(!store.Append(1, "x", Bytes(4, 0)));
        CHECK(store.Open(path, "id"));
        CHECK(store.Records().empty());
        CHECK(store.Append(1, "one", Bytes(1000, 1)));
        CHECK(store.Append(2, "one", Bytes(3, 2)));
        CHECK(!store.Append(1, "one", Bytes(5, 3))); // the first one stays
        CHECK(store.Append(1, "empty", {}));
        PipelineStore second; // the same game started twice: reads, never writes
        CHECK(second.Open(path, "id"));
        CHECK(!second.Append(1, "two", Bytes(5, 3)));
    }
    const auto full = fs::file_size(path);
    {
        PipelineStore store;
        CHECK(store.Open(path, "id"));
        CHECK(store.Note().empty());
        CHECK(store.Records().size() == 3);
        CHECK(store.Records()[0].name == "one" && store.Records()[0].type == 1);
        CHECK(store.Find(1, "one") && store.Find(1, "one")->data == Bytes(1000, 1));
        CHECK(store.Find(2, "one") && store.Find(2, "one")->data == Bytes(3, 2));
        CHECK(store.Find(1, "empty") && store.Find(1, "empty")->data.empty());
        CHECK(!store.Find(3, "one"));
        store.ForgetContents();
        CHECK(!store.Find(1, "one"));
        CHECK(!store.Append(1, "one", Bytes(5, 3)));
        CHECK(store.Append(1, "three", Bytes(50, 9)));
    }
    CHECK(fs::file_size(path) > full);

    // Cut off inside the last record: the others stay and the file continues from there.
    fs::resize_file(path, fs::file_size(path) - 10);
    {
        PipelineStore store;
        CHECK(store.Open(path, "id"));
        CHECK(store.Records().size() == 3);
        CHECK(!store.Note().empty());
        CHECK(fs::file_size(path) == full);
        CHECK(store.Append(1, "three", Bytes(50, 9)));
    }
    // A damaged byte in the last record.
    FlipByte(path, 5);
    {
        PipelineStore store;
        CHECK(store.Open(path, "id"));
        CHECK(store.Records().size() == 3);
        CHECK(store.Append(1, "four", Bytes(8, 9)));
    }
    {
        PipelineStore store;
        CHECK(store.Open(path, "id"));
        CHECK(store.Records().size() == 4 && store.Find(1, "four"));
        store.Reset();
        CHECK(store.Records().empty());
        CHECK(store.Append(1, "one", Bytes(6, 1)));
    }
    // The supplied cache is used while the own one knows less for this identity.
    const fs::path fresh = dir / "b.bin";
    {
        PipelineStore store;
        CHECK(store.Open(fresh, "id", path));
        CHECK(store.Records().size() == 1 && store.Find(1, "one"));
        CHECK(store.Append(1, "own", Bytes(6, 1)));
    }
    {
        PipelineStore store;
        CHECK(store.Open(fresh, "id", path));
        CHECK(store.Records().size() == 2 && store.Note().empty());
    }
    {
        PipelineStore store;
        CHECK(store.Open(fresh, "other", path)); // neither fits: started again
        CHECK(store.Records().empty() && !store.Note().empty());
    }
    {
        std::ofstream(dir / "junk.bin") << "not a cache at all, but long enough to read a header from";
        PipelineStore store;
        CHECK(store.Open(dir / "junk.bin", "id", dir / "missing.bin"));
        CHECK(store.Records().empty());
        CHECK(store.Append(1, "one", Bytes(6, 1)));
    }
    {
        PipelineStore store;
        CHECK(!store.Open("/dev/null/x.bin", "id"));
        CHECK(!store.Note().empty() && !store.IsOpen());
    }
    fs::remove_all(dir);
    std::printf(g_fail ? "%d check(s) failed\n" : "pipeline_store_test: PASS\n", g_fail);
    return g_fail != 0;
}
