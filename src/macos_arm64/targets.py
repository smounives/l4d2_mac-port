"""Target specifications for Left 4 Dead 2 macOS arm64 (Phase 2A + Phase 2B)."""

from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple


@dataclass(frozen=True)
class TargetSpec:
    """Declarative build target backed by a Valve .vpc or wildcard sources."""

    name: str
    output: str
    kind: str  # "dylib", "lib", or "exe"
    phase: str  # "2a", "2b", or "2b_lib"
    vpc: Optional[str] = None
    wildcard_globs: List[str] = field(default_factory=list)
    extra_sources: List[str] = field(default_factory=list)
    exclude_sources: List[str] = field(default_factory=list)
    extra_includes: List[str] = field(default_factory=list)
    exclude_includes: List[str] = field(default_factory=list)
    extra_defines: List[str] = field(default_factory=list)
    exclude_defines: List[str] = field(default_factory=list)
    extra_libs: List[str] = field(default_factory=list)
    exclude_libs: List[str] = field(default_factory=list)
    extra_frameworks: List[str] = field(default_factory=list)
    exclude_frameworks: List[str] = field(default_factory=list)
    extra_cflags: List[str] = field(default_factory=list)
    extra_cxxflags: List[str] = field(default_factory=list)
    extra_ldflags: List[str] = field(default_factory=list)
    macros: Dict[str, str] = field(default_factory=dict)
    skip_includes: List[str] = field(default_factory=list)
    generated_headers: List[Tuple[str, str, str]] = field(default_factory=list)


# Global include/define/framework filters applied across all VPC targets for arm64.
GLOBAL_SKIP_INCLUDES = (
    "protobuf_include.vpc",
    "protobuf_builder.vpc",
)

GLOBAL_EXCLUDE_DEFINES = frozenset({
    "WIN32",
    "_WIN32",
    "WINDOWS",
    "_WINDOWS",
    "WIN64",
    "_WIN64",
    "WIN32_LEAN_AND_MEAN",
    "LINUX",
    "_LINUX",
    "LINUX32",
    "LINUX64",
    "QUICKTIME_VIDEO",
    "FORCE_QUICKTIME",
    "ENABLE_CHROMEHTMLWINDOW",
    "RAD_TELEMETRY_ENABLED",
    "USE_TELEMETRY",
    "CEG",
    "USE_BREAKPAD_HANDLER",
    "PROTECTED_THINGS_ENABLE",
    "fopen=dont_use_fopen",
    "sprintf=use_Q_snprintf_instead_of_sprintf",
    "strncpy=use_Q_strncpy_instead",
    "_snprintf=use_Q_snprintf_instead",
    "vsnprintf=use_Q_vsnprintf_instead",
    "strcat=use_Q_strcat_instead",
})

GLOBAL_EXCLUDE_FRAMEWORKS = frozenset({
    "Quicktime",
    "QuickTime",
    "OpenGL",
})

# Built targets indexed by canonical stem name (as used in $Lib / $ImpLib).
BUILT_TARGET_STEMS = {
    "tier0": ("dylib", "libtier0.dylib"),
    "vstdlib": ("dylib", "libvstdlib.dylib"),
    "togl": ("dylib", "libtogl.dylib"),
    "tier1": ("lib", "tier1.a"),
    "tier2": ("lib", "tier2.a"),
    "tier3": ("lib", "tier3.a"),
    "mathlib": ("lib", "mathlib.a"),
    "appframework": ("lib", "appframework.a"),
    "vpklib": ("lib", "vpklib.a"),
    "bzip2": ("lib", "bzip2.a"),
    "bitmap": ("lib", "bitmap.a"),
    "vtf": ("lib", "vtf.a"),
    "bonesetup": ("lib", "bonesetup.a"),
    "choreoobjects": ("lib", "choreoobjects.a"),
    "dmxloader": ("lib", "dmxloader.a"),
    "particles": ("lib", "particles.a"),
    "particles_server": ("lib", "particles_server.a"),
    "shaderlib": ("lib", "shaderlib.a"),
    "videocfg": ("lib", "videocfg.a"),
    "vgui_controls": ("lib", "vgui_controls.a"),
    "vgui_surfacelib": ("lib", "vgui_surfacelib.a"),
    "matsys_controls": ("lib", "matsys_controls.a"),
    "responselib": ("lib", "responselib.a"),
    "gcsdk": ("lib", "gcsdk.a"),
    "matchmakingbase": ("lib", "matchmakingbase.a"),
    "raytrace": ("lib", "raytrace.a"),
    "libspeex": ("lib", "libspeex.a"),
}

# Mapping of external/third-party VPC library stems to macOS arm64 link flags.
EXTERNAL_LIB_FLAGS = {
    "steam_api": ["-L$(SRCDIR)/macos_arm64", "-lsteam_api"],
    "sdl2": ["-L/opt/homebrew/lib", "-lSDL2"],
    "jpeglib": ["-L/opt/homebrew/lib", "-ljpeg"],
    "libpng": ["-L/opt/homebrew/lib", "-lpng"],
    "libz": ["-lz"],
    "zlib": ["-lz"],
    "curl": ["-lcurl"],
    "libcurl": ["-lcurl"],
    "libcurlssl": ["-lcurl"],
    "libssl": ["-L/opt/homebrew/opt/openssl@3/lib", "-lssl"],
    "libcrypto": ["-L/opt/homebrew/opt/openssl@3/lib", "-lcrypto"],
    "iconv": ["-liconv"],
    "freetype": ["-L/opt/homebrew/lib", "-lfreetype"],
    "fontconfig": ["-L/opt/homebrew/lib", "-lfontconfig"],
    "openal": ["-framework", "OpenAL"],
    "rt": [],
}


TARGETS: List[TargetSpec] = [
    # ------------------------------------------------------------------
    # Phase 2A: Foundation + Launcher + Metal ToGL
    # (Havok vphysics_havok.dylib is prebuilt separately.)
    # ------------------------------------------------------------------
    TargetSpec(
        name="tier0",
        output="libtier0.dylib",
        kind="dylib",
        phase="2a",
        vpc="tier0/tier0.vpc",
        exclude_sources=["public/tier0/memoverride.cpp"],
        extra_libs=["iconv"],
    ),
    TargetSpec(
        name="vstdlib",
        output="libvstdlib.dylib",
        kind="dylib",
        phase="2a",
        vpc="vstdlib/vstdlib.vpc",
        extra_sources=["vstdlib/coroutine.cpp"],
        exclude_sources=["coroutine_osx"],
    ),
    TargetSpec(
        name="tier1",
        output="tier1.a",
        kind="lib",
        phase="2a",
        vpc="tier1/tier1.vpc",
    ),
    TargetSpec(
        name="tier2",
        output="tier2.a",
        kind="lib",
        phase="2a",
        vpc="tier2/tier2.vpc",
    ),
    TargetSpec(
        name="tier3",
        output="tier3.a",
        kind="lib",
        phase="2a",
        vpc="tier3/tier3.vpc",
    ),
    TargetSpec(
        name="mathlib",
        output="mathlib.a",
        kind="lib",
        phase="2a",
        vpc="mathlib/mathlib.vpc",
    ),
    TargetSpec(
        name="appframework",
        output="appframework.a",
        kind="lib",
        phase="2a",
        vpc="appframework/appframework.vpc",
        extra_sources=["appframework/sdlmgr.cpp"],
        exclude_sources=["appframework/cocoamgr.mm"],
        extra_includes=["/opt/homebrew/include/SDL2"],
        exclude_frameworks=["OpenGL"],
    ),
    TargetSpec(
        name="bzip2",
        output="bzip2.a",
        kind="lib",
        phase="2a",
        vpc="utils/bzip2/bzip2.vpc",
    ),
    TargetSpec(
        name="vpklib",
        output="vpklib.a",
        kind="lib",
        phase="2a",
        vpc="vpklib/vpklib.vpc",
    ),
    TargetSpec(
        name="filesystem_stdio",
        output="filesystem_stdio.dylib",
        kind="dylib",
        phase="2a",
        vpc="filesystem/filesystem_stdio.vpc",
    ),
    TargetSpec(
        name="launcher_main",
        output="hl2_osx",
        kind="exe",
        phase="2a",
        vpc="launcher_main/launcher_main.vpc",
        exclude_libs=["tier0", "vstdlib", "tier1"],
        extra_libs=["iconv"],
        extra_ldflags=["-Wl,-sectcreate,__TEXT,__info_plist,$(SRCDIR)/macos_arm64/hl2_osx_Info.plist"],
    ),
    TargetSpec(
        name="launcher",
        output="launcher.dylib",
        kind="dylib",
        phase="2a",
        vpc="launcher/launcher.vpc",
        extra_includes=["public/togl", "public/togl/linuxwin", "/opt/homebrew/include/SDL2"],
        extra_libs=["SDL2", "togl", "steam_api"],
        exclude_frameworks=["OpenGL"],
    ),
    TargetSpec(
        name="togl",
        output="libtogl.dylib",
        kind="dylib",
        phase="2a",
        wildcard_globs=[
            "togl_metal/*.cpp",
            "togl_metal/*.mm",
            "togl_metal/*/*.cpp",
            "togl_metal/*/*.mm",
        ],
        exclude_sources=["test_*.cpp", "test_*.mm", "test_*.c"],
        extra_includes=[
            "common",
            "public",
            "public/tier0",
            "public/tier1",
            "togl_metal",
            "public/togl",
            "public/togl/linuxwin",
            "/opt/homebrew/include/SDL2",
        ],
        extra_defines=[
            "TOGL_DLL_EXPORT",
            "DX_TO_GL_ABSTRACTION",
            "GL_GLEXT_PROTOTYPES",
            "USE_SDL",
        ],
        extra_libs=["tier0", "vstdlib", "tier1", "SDL2", "iconv"],
        extra_frameworks=["Metal", "QuartzCore", "Cocoa", "AppKit", "Foundation", "IOKit"],
    ),
    # vphysics.dylib is provided by prebuilt statically-recompiled Havok
    # (build_arm64/bin/vphysics_havok.dylib).

    # ------------------------------------------------------------------
    # Phase 2B Static Library Dependencies
    # ------------------------------------------------------------------
    TargetSpec(
        name="bitmap",
        output="bitmap.a",
        kind="lib",
        phase="2b_lib",
        vpc="bitmap/bitmap.vpc",
    ),
    TargetSpec(
        name="vtf",
        output="vtf.a",
        kind="lib",
        phase="2b_lib",
        vpc="vtf/vtf.vpc",
    ),
    TargetSpec(
        name="bonesetup",
        output="bonesetup.a",
        kind="lib",
        phase="2b_lib",
        vpc="bonesetup/bonesetup.vpc",
    ),
    TargetSpec(
        name="choreoobjects",
        output="choreoobjects.a",
        kind="lib",
        phase="2b_lib",
        vpc="choreoobjects/choreoobjects.vpc",
    ),
    TargetSpec(
        name="dmxloader",
        output="dmxloader.a",
        kind="lib",
        phase="2b_lib",
        vpc="dmxloader/dmxloader.vpc",
    ),
    TargetSpec(
        name="particles",
        output="particles.a",
        kind="lib",
        phase="2b_lib",
        vpc="particles/particles.vpc",
    ),
    TargetSpec(
        name="particles_server",
        output="particles_server.a",
        kind="lib",
        phase="2b_lib",
        vpc="particles_server/particles_server.vpc",
    ),
    TargetSpec(
        name="shaderlib",
        output="shaderlib.a",
        kind="lib",
        phase="2b_lib",
        vpc="materialsystem/shaderlib/shaderlib.vpc",
    ),
    TargetSpec(
        name="videocfg",
        output="videocfg.a",
        kind="lib",
        phase="2b_lib",
        vpc="videocfg/videocfg.vpc",
    ),
    TargetSpec(
        name="vgui_controls",
        output="vgui_controls.a",
        kind="lib",
        phase="2b_lib",
        vpc="vgui2/vgui_controls/vgui_controls.vpc",
        exclude_sources=["public/html/htmlprotobuf.cpp", "htmlmessages.pb.cc"],
    ),
    TargetSpec(
        name="vgui_surfacelib",
        output="vgui_surfacelib.a",
        kind="lib",
        phase="2b_lib",
        vpc="vgui2/vgui_surfacelib/vgui_surfacelib.vpc",
        extra_sources=["vgui2/vgui_surfacelib/linuxfont.cpp"],
        exclude_sources=["vgui2/vgui_surfacelib/osxfont.cpp"],
        extra_includes=["/opt/homebrew/include/freetype2"],
    ),
    TargetSpec(
        name="matsys_controls",
        output="matsys_controls.a",
        kind="lib",
        phase="2b_lib",
        vpc="vgui2/matsys_controls/matsys_controls.vpc",
    ),
    TargetSpec(
        name="responselib",
        output="responselib.a",
        kind="lib",
        phase="2b_lib",
        vpc="responselib/responselib.vpc",
    ),
    TargetSpec(
        name="gcsdk",
        output="gcsdk.a",
        kind="lib",
        phase="2b_lib",
        vpc="gcsdk/gcsdk_game.vpc",
    ),
    TargetSpec(
        name="matchmakingbase",
        output="matchmakingbase.a",
        kind="lib",
        phase="2b_lib",
        vpc="matchmaking/matchmaking_base.vpc",
    ),
    TargetSpec(
        name="raytrace",
        output="raytrace.a",
        kind="lib",
        phase="2b_lib",
        vpc="raytrace/raytrace.vpc",
    ),
    TargetSpec(
        name="libspeex",
        output="libspeex.a",
        kind="lib",
        phase="2b_lib",
        wildcard_globs=["engine/voice_codecs/speex/source/libspeex/*.c"],
        exclude_sources=["testenc.c", "testenc_uwb.c", "testenc_wb.c"],
        extra_includes=["engine/voice_codecs/speex/source/libspeex"],
    ),

    # ------------------------------------------------------------------
    # Phase 2B Engine / Material / VGUI / Game / Audio Modules
    # ------------------------------------------------------------------
    TargetSpec(
        name="engine",
        output="engine.dylib",
        kind="dylib",
        phase="2b",
        vpc="engine/engine.vpc",
        extra_sources=["engine/audio/private/snd_dev_sdl.cpp", "macos_arm64/mac_video_player.mm"],
        exclude_sources=["snd_dev_openal.cpp", "quicktime", "qtmovie"],
        extra_includes=["public/togl", "public/togl/linuxwin", "macos_arm64", "/opt/homebrew/include/SDL2"],
        extra_libs=["togl", "steam_api", "jpeglib", "libpng", "curl", "libz", "SDL2", "iconv"],
        exclude_frameworks=["OpenAL"],
        extra_frameworks=["AudioToolbox", "CoreAudio", "AudioUnit", "AppKit", "IOKit", "Foundation", "AVFoundation", "CoreMedia", "CoreVideo", "QuartzCore"],
    ),
    TargetSpec(
        name="materialsystem",
        output="materialsystem.dylib",
        kind="dylib",
        phase="2b",
        vpc="materialsystem/materialsystem.vpc",
        extra_libs=["jpeglib", "libpng", "libz", "iconv"],
    ),
    TargetSpec(
        name="shaderapidx9",
        output="shaderapidx9.dylib",
        kind="dylib",
        phase="2b",
        vpc="materialsystem/shaderapidx9/shaderapidx9.vpc",
        extra_includes=["public/togl", "public/togl/linuxwin", "/opt/homebrew/include/SDL2"],
        extra_libs=["togl", "SDL2", "jpeglib", "libpng", "libz", "iconv"],
    ),
    TargetSpec(
        name="stdshader_dx9",
        output="stdshader_dx9.dylib",
        kind="dylib",
        phase="2b",
        vpc="materialsystem/stdshaders/stdshader_dx9.vpc",
    ),
    TargetSpec(
        name="studiorender",
        output="studiorender.dylib",
        kind="dylib",
        phase="2b",
        vpc="studiorender/studiorender.vpc",
        extra_libs=["jpeglib", "libpng", "libz", "iconv"],
    ),
    TargetSpec(
        name="datacache",
        output="datacache.dylib",
        kind="dylib",
        phase="2b",
        vpc="datacache/datacache.vpc",
    ),
    TargetSpec(
        name="vgui2",
        output="vgui2.dylib",
        kind="dylib",
        phase="2b",
        vpc="vgui2/src/vgui_dll.vpc",
        extra_includes=["/opt/homebrew/include/freetype2", "/opt/homebrew/include/SDL2"],
        extra_libs=["SDL2", "freetype", "fontconfig", "iconv"],
    ),
    TargetSpec(
        name="vguimatsurface",
        output="vguimatsurface.dylib",
        kind="dylib",
        phase="2b",
        vpc="vguimatsurface/vguimatsurface.vpc",
        extra_includes=[
            "public/togl",
            "public/togl/linuxwin",
            "/opt/homebrew/include/freetype2",
            "/opt/homebrew/include/SDL2",
        ],
        extra_libs=["togl", "SDL2", "freetype", "fontconfig", "jpeglib", "libpng", "libz", "iconv"],
    ),
    TargetSpec(
        name="gameui",
        output="gameui.dylib",
        kind="dylib",
        phase="2b",
        vpc="gameui/gameui.vpc",
        extra_sources=["macos_arm64/mac_video_player.mm"],
        extra_includes=["macos_arm64", "/opt/homebrew/include/SDL2"],
        extra_libs=["SDL2", "jpeglib", "libpng", "libz", "steam_api", "iconv"],
        extra_frameworks=["AppKit", "Foundation", "AVFoundation", "CoreMedia", "CoreVideo", "QuartzCore", "ImageIO", "CoreGraphics"],
    ),
    TargetSpec(
        name="serverbrowser",
        output="serverbrowser.dylib",
        kind="dylib",
        phase="2b",
        vpc="serverbrowser/serverbrowser.vpc",
    ),
    TargetSpec(
        name="inputsystem",
        output="inputsystem.dylib",
        kind="dylib",
        phase="2b",
        vpc="inputsystem/inputsystem.vpc",
        extra_includes=["/opt/homebrew/include/SDL2"],
        extra_libs=["SDL2", "iconv", "steam_api"],
    ),
    TargetSpec(
        name="client",
        output="client.dylib",
        kind="dylib",
        phase="2b",
        vpc="game/client/client_left4dead2.vpc",
        exclude_sources=["libcurl"],
        extra_libs=["SDL2", "curl", "libssl", "libcrypto", "jpeglib", "libpng", "libz", "steam_api", "iconv"],
        extra_ldflags=["-Wl,-rpath,@loader_path/../../bin"],
        extra_frameworks=["ImageIO", "CoreGraphics"],
        macros={"GAMENAME": "left4dead2"},
    ),
    TargetSpec(
        name="server",
        output="server.dylib",
        kind="dylib",
        phase="2b",
        vpc="game/server/server_left4dead2.vpc",
        extra_includes=["$(OBJ_DIR)/server/nut_inc"],
        extra_libs=["steam_api", "jpeglib", "libpng", "libz", "iconv"],
        extra_ldflags=["-Wl,-rpath,@loader_path/../../bin"],
        extra_frameworks=["ImageIO", "CoreGraphics"],
        macros={"GAMENAME": "left4dead2"},
        generated_headers=[
            ("game/server/spawn_helper.nut", "$(OBJ_DIR)/server/nut_inc/spawn_helper_nut.h", "g_Script_spawn_helper"),
            ("game/server/vscript_server.nut", "$(OBJ_DIR)/server/nut_inc/vscript_server_nut.h", "g_Script_vscript_server"),
            ("game/server/terror/director_tuning_base_script.nut", "$(OBJ_DIR)/server/nut_inc/director_tuning_base_script_nut.h", "g_Script_director_tuning_base_script"),
        ],
    ),
    TargetSpec(
        name="matchmaking",
        output="matchmaking.dylib",
        kind="dylib",
        phase="2b",
        vpc="matchmaking/matchmaking_left4dead2.vpc",
        extra_ldflags=["-Wl,-rpath,@loader_path/../../bin"],
    ),
    TargetSpec(
        name="vscript",
        output="vscript.dylib",
        kind="dylib",
        phase="2b",
        vpc="vscript/vscript.vpc",
    ),
    TargetSpec(
        name="soundemittersystem",
        output="soundemittersystem.dylib",
        kind="dylib",
        phase="2b",
        vpc="soundemittersystem/soundemittersystem.vpc",
    ),
    TargetSpec(
        name="scenefilecache",
        output="scenefilecache.dylib",
        kind="dylib",
        phase="2b",
        vpc="scenefilecache/scenefilecache.vpc",
    ),
    TargetSpec(
        name="vaudio_speex",
        output="vaudio_speex.dylib",
        kind="dylib",
        phase="2b",
        vpc="engine/voice_codecs/speex/vaudio_speex.vpc",
        exclude_sources=["libspeex.a"],
        extra_libs=["libspeex"],
    ),
    TargetSpec(
        name="vaudio_miles",
        output="vaudio_miles.dylib",
        kind="dylib",
        phase="2b",
        vpc="engine/voice_codecs/miles/vaudio_miles.vpc",
        exclude_sources=["libMilesX86.dylib", "mss32.lib", "libMiles.so"],
        extra_frameworks=["AudioToolbox", "CoreFoundation"],
    ),
    TargetSpec(
        name="shaderapiempty",
        output="shaderapiempty.dylib",
        kind="dylib",
        phase="2b_extra",
        vpc="materialsystem/shaderapiempty/shaderapiempty.vpc",
    ),
]
