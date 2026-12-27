# SPDX-License-Identifier: GPL-2.0-or-later
# Writes ps4gpu_cache_id.h: a hash of the sources that decide what the pipeline cache holds
# (docs/dev/pipeline-cache.md). cmake -DLIST=<file with one source per line> -DOUT=<header> -P cache_id.cmake
file(STRINGS ${LIST} sources)
set(all "")
foreach(source IN LISTS sources)
    file(SHA256 ${source} hash)
    get_filename_component(name ${source} NAME)
    string(APPEND all "${name} ${hash}\n")
endforeach()
string(SHA256 id "${all}")
string(SUBSTRING ${id} 0 32 id)
file(WRITE ${OUT} "#pragma once\n#define PS4GPU_CACHE_ID \"${id}\"\n")
