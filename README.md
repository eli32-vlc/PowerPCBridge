# PowerPCBridge

PowerPCBridge runs Leopard-era Mac software on modern Apple silicon Macs without a virtual machine, a booted guest system or a full-machine disk image.

The compatibility engine loads each old program into an ordinary macOS process, translates PowerPC or 32-bit Intel instructions to ARM64, runs the program with Apple's own Mac OS X 10.5 userland, and answers the old kernel interface in the bridge. Compatible guest windows appear as individual macOS windows, with their menus mirrored into the real menu bar. The full desktop viewer remains available as a diagnostic fallback.

## What the launcher does

PowerPCBridge.app organizes each Leopard environment as a bottle. The sidebar selects bottles and advanced maintenance pages. The bottle view keeps applications, system import state, run settings and compatibility results in separate sections.

The launcher can:

- build the compatibility engine;
- import a Leopard system root from your own Mac OS X 10.5 install DVD image;
- install applications, simple installer packages and application disk images into a bottle;
- create double-clickable application shortcuts under `/Applications/PowerPCBridge`;
- inspect PowerPC, 32-bit Intel, universal and PEF/CFM binaries;
- inspect linked Mach-O libraries and report files missing from the Leopard system root;
- run programs as PowerPC, 32-bit Intel or automatic;
- bridge Leopard Bonjour clients to the Mac's current mDNSResponder;
- stop one run or end every engine process.

## Why a Leopard DVD image is needed

Apple's Leopard libraries and frameworks are copyrighted and cannot be redistributed here. The importer extracts them locally from your own retail Mac OS X 10.5 install DVD image.

This is not system emulation. The image is not booted, its kernel is not run, and no virtual disk is attached. The bridge uses the image as a source of original userland system files, then translates those files and the target application in ordinary host processes.

## Requirements

- An Apple silicon Mac.
- macOS 14 or later.
- Xcode command line tools, CMake and Ninja.
- Your own retail Mac OS X 10.5 Leopard install DVD image. The retail image is universal and contains both PowerPC and Intel system files.
- Leopard-era programs to run. Apple software is not included in this repository.

The validated retail image is Mac OS X 10.5.4, build 9E25:

| Property | Value |
| --- | --- |
| Format | Universal PowerPC/Intel install DVD ISO |
| Size | 8,413,577,216 bytes |
| SHA-256 | `5ef6ea01b7d3fafe7dd0d7afc37ae577e334acc7b871b178c6b6197a31d269d5` |
| MD5 | `49b3720308d6eb5bf6a0a136c0d141cd` |

PowerPC programs do not need Intel SMC keys. The keys are only needed for Leopard's encrypted Intel system programs.

## Build

```bash
cmake -S . -B build -G Ninja
cmake --build build
sh gui/build.sh
sh gui/package-dmg.sh
```

The launcher is written to `gui/build/PowerPCBridge.app`. The distributable disk image is written to `gui/build/PowerPCBridge.dmg` and uses a drag-to-Applications layout.

## Import Leopard and run a program

Open `PowerPCBridge.app`, choose **Import Leopard DVD…**, and select your install DVD image. Then choose an application or executable and choose **Run**.

The same steps work from the command line:

```bash
sh tools/import-sysroot.sh /path/to/leopard-install-dvd.iso
export COCAINE_SYSROOT=$PWD/sysroots/10.5
./build/cocaine /path/to/program.app
```

The engine executable and low-level environment variables currently keep the upstream `cocaine` name. The user-facing launcher and product are PowerPCBridge.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

The repository includes freestanding PowerPC and 32-bit Intel guest binaries, so the CPU translators and kernel layer have test coverage without Apple system files. Tests that need a Leopard system root or host networking skip themselves when those inputs are unavailable.

## Current compatibility boundary

The engine already runs Leopard command-line tools, Cocoa and Carbon applications, games, sound, OpenGL, OpenAL, file sharing through mounted volumes, and the guest window server.

Known limitations include incomplete QuickTime support, no Finder or Dock, limited routing socket support, incomplete behavior in some complex text-editing layouts, and installer packages that depend on custom installer scripts. Simple package payloads, application bundles and application disk images install through the launcher.

## License and provenance

PowerPCBridge is derived from [cocaine](https://github.com/sawyerthemiller/cocaine), which is licensed under GPL 3.0 or later. PowerPCBridge keeps the same license. See [LICENSE](LICENSE).

Apple's Mac OS X files and the programs run inside PowerPCBridge are not part of this repository. You bring your own licensed copies.
