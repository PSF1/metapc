# How to Build MetaPC
You will need the following libraries and buildtools (and their dependencies):
- SDL2
- wxWidgets 3.x (including the aui and net components; on Linux wxWidgets needs libcurl for
  web requests, used by the motherboard search)
- OpenAL
- CMake
- ALSA (Linux only)
- GTK3 Dev Package (Linux only)
- PCap
- LibSlirp
- TinyCC's libtcc (optional: for the C plugins, with `-DPCEM_TINYCC=ON`; see [c-plugins.md](c-plugins.md); without it the OPTi 82C802G boards are left out)
- zlib (optional: only the 80186/80188 and V20/V30 CPU tests use it)
- Ninja (Recommended, but you can use a Makefile generator if you prefer)

Open a terminal window, navigate to the MetaPC directory, create a build directory, then enter in that build directory: 
```
cmake -G "Ninja" -DCMAKE_BUILD_TYPE=Release ..
ninja
```

then `./src/pcem` to run on most platforms, and open `./src/MetaPC.app` on macOS

`ctest` runs the unit tests (among them, the 8088/8086 CPU tests for both the built-in core and its
C plugin, and the 80186/80188 and V20/V30 tests, which need zlib; the CPU plugin tests need
`-DPCEM_TINYCC=ON`).

`tools/coverage.sh` measures how much of MetaPC the tests run: it builds MetaPC and its tests with gcov
(`-DPCEM_COVERAGE=ON`, Debug) in `build-coverage`, runs `ctest` and the whole-machine tests
(`tests/machine`, `tests/mcp/boot_test.py`) on it and reports with gcovr (`pip install gcovr`, or
MSYS2's `mingw-w64-ucrt-x86_64-gcovr`): `build-coverage/coverage/index.html`, and a table per area in
`areas.md`. Arguments after `--` go to cmake, such as `-DTINYCC_ROOT=...` (and `-DMSYS=TRUE` in MSYS2).
GitHub Actions runs it on Linux after every push to `dev` (the Coverage workflow).

BIOS ROM images, configuration files, and other data are stored in `~/.pcem` on non-macOS platforms. You can also create a `.pcem` folder with
the Binary, and run it in a portable mode.

The configure options are specified below. They are in the format of -D`Option`=`Value`. `Value` under here is the
default value.
```
  -DCMAKE_BUILD_TYPE=Release : Generate release build. Recommended for regular use.
  -DCMAKE_BUILD_TYPE=Debug   : Compile with debugging enabled.
  -DPCEM_DISPLAY_ENGINE=wxWidgets : Compile with the WxWidgets Display Engine. Default
  -DPCEM_DISPLAY_ENGINE=SDL  : Compile with the SDL Display Engine. This is more of a sample for additional GUI's but is here for postarity.
  -DUSE_NETWORKING=ON        : Build with networking support.
  -DUSE_PCAP_NETWORKING=ON   : Build with pcap networking support. (Needs USE_NETWORKING to compile) Requires libpcap.
  -DFORCE_X11=ON             : Enables a hack to force X11 on Wayland systems. See #128 for details. (Linux Only)
  -DPLUGIN_ENGINE=ON         : Build with plugin support. Builds libpcem-plugin-api and links MetaPC with it.
  -DPCEM_TINYCC=OFF          : Build with C component plugins, compiled at run time by TinyCC. Requires libtcc (see TINYCC_ROOT).
  -DPCEM_BUILD_TESTS=ON      : Build the unit tests, run with ctest.
  -DPCEM_COVERAGE=OFF        : Build with gcov instrumentation, unoptimised (needs Debug; see tools/coverage.sh).
  -DPCEM_MARCH=x86_64-v2     : Change the architecture used for generated instructions, by default we set it for
                               >= Nehalem for Intel, and >= Bulldozer for AMD. 
```

If you are using -DCMAKE_BUILD_TYPE=Debug, there are some more debug options you can enable if needed
```
  -DPCEM_SLIRP_DEBUG=OFF           : Build MetaPC with SLIRP_DEBUG debug output
  -DPCEM_RECOMPILER_DEBUG=OFF      : Build MetaPC with RECOMPILER_DEBUG debug output
  -DPCEM_NE2000_DEBUG=OFF          : Build MetaPC with NE2000_DEBUG debug output
  -DPCEM_EMU8K_DEBUG_REGISTERS=OFF : Build MetaPC with EMU8K_DEBUG_REGISTERS debug output
  -DPCEM_SB_DSP_RECORD_DEBUG=OFF   : Build MetaPC with SB_DSP_RECORD_DEBUG debug output
  -DPCEM_MACH64_DEBUG=OFF          : Build MetaPC with MACH64_DEBUG debug output
  -DPCEM_DEBUG_EXTRA=OFF           : Build MetaPC with DEBUG_EXTRA debug output
```

If you are using -DCMAKE_BUILD_TYPE=RelWithDebInfo, there are additional options you can do
```
  -DPCEM_RELDEB_AS_RELEASE=ON     : Builds RelWithDebInfo with debugging logging enabled when this is off
```

They are some extra modules you can add if you build with `-DUSE_EXPERIMENTAL=ON`. These modules are untested.
incomplete, and may or may not be in a future build of MetaPC. We do not provide builds with these enabled as
well. It is also possible they may not even build.
```
  -DUSE_EXPERIMENTAL_PGC=ON       : Build MetaPC with Professional Graphics Controller support.
  -DUSE_EXPERIMENTAL_PRINTER=ON   : Build MetaPC with Printer support. Requires freetype.
``` 

On Windows, if you want to use PCAP networking, you will need to install [npcap](https://npcap.com) and replace the libpcap.dll in the MetaPC dir using the wpcap.dll installed in C:\Windows\System32  
