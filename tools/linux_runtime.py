"""Wire the Linux game services into the CPU translator's Ninja graph.

Expects these ignored local inputs under build/linux: gpu (the runtime/gpu CMake build
and its extracted dependency sysroot), sdl (SDL3 headers), and codecs (pinned libatrac9
and minimp3 checkouts plus FFmpeg headers). The executable links the system SDL3,
FFmpeg, FreeType and OpenSSL libraries.
"""
import io
from pathlib import Path
import shutil
import subprocess
import tarfile

import bootstrap

ROOT = Path(__file__).resolve().parents[1]

SERVICES = """
modules/libSceNet/ps4_net modules/libSceNetCtl/ps4_netctl
modules/libSceVideodec/ps4_videodec modules/libSceVideodec/ps4_videodec_h264
modules/libSceVideoOut/ps4_videoout modules/libSceGnmDriver/ps4_gnmdriver
modules/libSceGnmDriver/ps4_gpu_shadps4 linux/linux_host linux/pad linux/dialogs linux/audio linux/settings_menu linux/web modules/libSceVideoOut/ps4_render_size
core/ps4_host_pause core/ps4_input_map core/ps4_game_mouse core/ps4_game core/ps4_cross_save core/monocypher
modules/libScePad/ps4_p3d_menu_mouse modules/libSceVideoOut/ps4_frame_time
kernel/syscalls/ps4_syscalls
modules/libkernel/ps4_kernel_sys modules/libkernel/ps4_ulobjmgr
modules/libScePosix/ps4_posix
modules/libSceAppContent/ps4_app_content modules/libSceAudioIn/ps4_audioin
modules/libSceAudioOut/ps4_audioout modules/libSceAjm/ps4_ajm
modules/libSceFreeType/ps4_freetype modules/libSceHttp/ps4_http
modules/libSceIme/ps4_ime modules/libSceJson2/ps4_json2
modules/libSceNp/ps4_np modules/libSceNpTrophy/ps4_trophy
modules/libScePlayGo/ps4_playgo modules/libSceRandom/ps4_random
modules/libSceRtc/ps4_rtc modules/libSceSaveData/ps4_savedata
modules/libSceScreenShot/ps4_screenshot modules/libSceSharePlay/ps4_shareplay
modules/libSceSsl/ps4_ssl modules/libSceSystemService/ps4_system_service
modules/libSceUserService/ps4_user_service modules/libSceVideoRecording/ps4_video_recording
""".split()


def service_sources(out):
    """The services above and every source of runtime/games: the hook profiles call into all of them."""
    games = sorted(str(p.relative_to(out)) for p in (out / "runtime/games").rglob("*.c"))
    return ["runtime/" + source + ".c" for source in SERVICES] + games


def configure_kit(out, graph, sources):
    """The AppImage's kit (decision 0012): static FFmpeg, OpenSSL and FreeType, libps4gpu.so and SDL3
    copied next to the game (translated/lib, RPATH $ORIGIN/lib), headers and codec sources from the kit."""
    kit = ROOT / "kit"
    for name, _, _ in bootstrap.PS4RECOMP_3RDPARTY[:2]:
        if not (out / name).exists():
            shutil.copytree(kit / "codecs" / name, out / name)
    sources += sorted(str(p.relative_to(out)) for p in (out / "libatrac9/C/src").glob("*.c"))
    include = sorted(str(p.relative_to(out)) for p in (out / "runtime").rglob("*") if p.is_dir())
    for name in ("linux_host.h", "linux_host.c", "pad.c", "dialogs.c", "audio.c", "settings_menu.c", "web.c"):
        shutil.copy2(ROOT / "runtime/linux" / name, out / "runtime/linux" / name)
    for target, link in ((kit, "kit"), (ROOT / "runtime/gpu/ps4gpu", "gpu")):
        if not (out / link).is_symlink():
            (out / link).symlink_to(target, target_is_directory=True)
    shutil.copytree(kit / "lib", out / "lib", dirs_exist_ok=True)
    flags = " ".join("-I" + d for d in include) + " -Ilibatrac9/C/src -Iminimp3 -Ikit/include -Ikit/include/freetype2"
    flags += " -Igpu -DPS4_LINUX_GAME -DPS4_GPU_BACKEND_SHADPS4=1"
    static = " ".join(f"kit/static/{name}" for name in ("libavcodec.a", "libavutil.a", "libfreetype.a"))
    link = f"{static} -Llib -l:libps4gpu.so -l:libSDL3.so.0 -lm -ldl -pthread -Wl,--disable-new-dtags,-rpath,'$$ORIGIN/lib'"
    graph = graph.replace("build main.c.o: cc main.c\n", f"build main.c.o: cc main.c\n  cflags = $cflags {flags}\n")
    edges = "".join(f"build {src}.o: cc {src}\n  cflags = $cflags {flags}\n" for src in sources)
    objects = " ".join(src + ".o" for src in sources)
    graph = graph.replace("build ps4_app: link ", edges + "build ps4_app: link " + objects + " ")
    if "-lcrypto -o" not in graph:
        raise ValueError("the translator's link line has no -lcrypto to replace")
    (out / "build.ninja").write_text(graph.replace("-lcrypto -o", f"kit/static/libcrypto.a {link} -o"))


def configure(out, graph):
    if (ROOT / "kit/kit.json").is_file():
        return configure_kit(out, graph, service_sources(out))
    gpu = ROOT / "build/linux/gpu/cmake"
    if not (gpu / "link.rsp").is_file():
        raise ValueError(f"Configure the Linux GPU library first (missing {gpu / 'link.rsp'})")
    # Keep the GPU library current with runtime/gpu before linking against it.
    subprocess.run(["ninja", "-C", gpu, "ps4gpu"], check=True)
    sources = service_sources(out)
    for name, _, pin in bootstrap.PS4RECOMP_3RDPARTY[:2]:
        repo = ROOT / "build/linux/codecs" / name
        if bootstrap.git_head(repo) != pin:
            raise ValueError(f"Missing {name} at {pin} under {repo}")
        folder = out / name
        if not folder.exists():
            folder.mkdir()
            files = ["C/src"] if name == "libatrac9" else ["minimp3.h"]
            data = subprocess.check_output(["git", "-C", repo, "archive", pin, *files])
            with tarfile.open(fileobj=io.BytesIO(data)) as archive:
                archive.extractall(folder, filter="data")
    sources += sorted(str(p.relative_to(out)) for p in (out / "libatrac9/C/src").glob("*.c"))
    include = sorted(str(p.relative_to(out)) for p in (out / "runtime").rglob("*") if p.is_dir())
    flags = " ".join("-I" + d for d in include) + " -Ilibatrac9/C/src -Iminimp3 -I/usr/include/freetype2"
    for name in ("linux_host.h","linux_host.c","pad.c","dialogs.c","audio.c","settings_menu.c","web.c"):
        shutil.copy2(ROOT / "runtime/linux" / name, out / "runtime/linux" / name)
    for prefix, dst in ((ROOT / "build/linux/sdl/usr/include", "sdl"),
                        (ROOT / "runtime/gpu/ps4gpu", "gpu"),
                        (ROOT / "build/linux/gpu", "gpu-build")):
        if not (out / dst).is_symlink():
            (out / dst).symlink_to(prefix, target_is_directory=True)
    flags += " -Igpu-build/../codecs/usr/include/ffmpeg -Isdl -Igpu -DPS4_LINUX_GAME -DPS4_GPU_BACKEND_SHADPS4=1"
    link = "-l:libavcodec.so.62 -l:libavutil.so.60 -lfreetype @gpu-build/cmake/link.rsp -Wl,--disable-new-dtags,-rpath,'$$ORIGIN/gpu-build/sysroot/usr/lib64'"
    graph = graph.replace("build main.c.o: cc main.c\n", f"build main.c.o: cc main.c\n  cflags = $cflags {flags}\n")
    edges = "".join(f"build {src}.o: cc {src}\n  cflags = $cflags {flags}\n" for src in sources)
    objects = " ".join(src + ".o" for src in sources)
    graph = graph.replace("build ps4_app: link ", edges + "build ps4_app: link " + objects + " ")
    (out / "build.ninja").write_text(graph.replace("-lcrypto -o", f"-lcrypto {link} -o"))
