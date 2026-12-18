# NDI Monitor

NDI Monitor connects to a Full NDI stream using the native NDI SDK. All builds present video through an accelerated SDL2 KMS/DRM renderer by default.

## Features
- Manage NDI sources using the integrated web server
- Save a source to restore on startup and configure the NDI receiver ID
- Choose the live video pipeline for your GPU, and view CPU usage, uptime, NDI SDK version, and renderer details, with a one-click process restart
- Display black or an uploaded image or looping video when no source is selected
- Direct SDK capture with GPU-scaled KMS/DRM output
- Uses the latest version of NDI - NDI 6


### Display requirements

No external player, X11, or Wayland dependency is required. The NDI SDK provides stream decoding and FFmpeg libraries decode idle media. Audio playback is not supported.

All builds use SDL2's KMS/DRM video driver and an accelerated, vertical-sync renderer. They require an SDL2 package built with KMS/DRM support, a compatible Linux graphics driver with KMS enabled, access to the primary DRM device (normally through the `video` group), and exclusive use of the display. On Raspberry Pi, enable the KMS graphics driver; legacy framebuffer-only configurations cannot use this renderer. The installer includes `libsdl2-2.0-0`, `libgl1-mesa-dri`, and `libgbm1`.

Live video uses the NDI SDK frame synchronizer, pulling a frame on each display refresh instead of replacing a single pending frame on network arrival. This corrects sender/display clock differences and arrival jitter. Repeated synchronized frames reuse the existing texture when a valid sender timestamp identifies them. SDK frame buffers are uploaded without an intermediate application pixel copy and released before waiting for v-sync.

Uploads reuse one source-sized SDL streaming texture. Each presentation clears the display before drawing, preserving consistent behavior across graphics drivers. SDL and driver-side transfer costs remain.

**Settings → Video pipeline** selects how live video reaches the GPU: **Automatic** (default), **Native UYVY**, **GPU YUV 4:2:0**, or **SDK RGB**. Automatic picks native UYVY, then GPU YUV 4:2:0, then SDK RGB, based on what the renderer advertises. A forced choice the renderer does not support falls back to Automatic, with the reason shown in the web interface and service log. Native UYVY is listed for Linux devices whose SDL renderer supports packed YUV textures; SDL's OpenGL and OpenGL ES2 renderers, including on Raspberry Pi, do not. Saving restarts the active stream with the new pipeline.

The receiver uses UYVY directly when the SDL renderer advertises native UYVY support. SDL's OpenGL and OpenGL ES2 renderers do not, but they do advertise planar YUV 4:2:0 (IYUV) with GPU color conversion. On those renderers each new UYVY frame is written in a single pass directly into SDL's locked streaming IYUV texture (luma copied, each vertical pair of chroma rows averaged), and the GPU converts to RGB. A 4K upload is 12 MB instead of 33 MB for BGRA, and neither the SDK nor SDL converts YUV to RGB on the CPU. Vertical chroma resolution is halved (4:2:2 to 4:2:0). Only renderers with neither format request BGRX/BGRA from the SDK, avoiding SDL's hidden software YUV-to-RGB path. Sources with alpha use BGRA with blending disabled. SDK decoding, the 4:2:0 repacking pass, SDL texture uploads, and driver-side transfers still use CPU and memory bandwidth; this is not an end-to-end zero-copy pipeline.

For idle video, common 8-bit YUV420 frames are retained from FFmpeg and uploaded directly to a planar YUV texture when the accelerated renderer advertises support, avoiding an intermediate copy and CPU conversion to BGRA. Other pixel formats or color matrices still require CPU conversion. FFmpeg automatically selects multiple decoder threads when the codec and system support them; the service log reports the selected count and threading mode. Decoding remains CPU-based, and multiple threads can increase memory use, startup latency, and total CPU usage. Some codecs cannot decode in parallel.

Run on a dedicated console without a desktop: KMS/DRM takes control of the display and cannot share it with a desktop compositor. Video is scaled with nearest-neighbor sampling to fit the active mode, preserving the NDI picture aspect ratio with black bars where necessary. Live playback polls web controls without an added sleep and is paced by SDL v-sync; idle video uses frame-ready notifications. Frame rate and latency still depend on the sender, network, SDK, renderer, and display refresh rate. Frame synchronization may repeat or drop frames to match those clocks, and retains the previous image during temporary source interruptions.

### Diagnosing live frame drops

Startup logs show the SDL renderer, display refresh rate, and selected NDI pixel path. Every five seconds, `Video:` reports texture uploads/s, presentations/s, maximum capture/upload/presentation times, cumulative SDK received/dropped video counts, whole-process CPU usage (100% is one fully occupied CPU core; SDK threads are included), and the display thread's own CPU usage. The difference between the two is mostly NDI SDK receiving and decoding; the display-thread figure covers repacking, SDL uploads, and drawing. For a stable 30 fps source on a 60 Hz display, approximately 30 uploads/s and 60 presentations/s is expected after startup; repeat presentations are intentional, not dropped source frames. Undefined sender timestamps disable upload deduplication.

Use `journalctl -u ndi_monitor -f` to inspect these measurements. Increasing SDK dropped counts indicate receiver-side losses, not the frame synchronizer's intentional clock correction. Long upload times point to conversion/transfer cost; presentation time includes the normal v-sync wait. A low presentation rate with short capture/upload times also warrants checking display mode and blocking web operations. These diagnostics do not establish whether packet loss, decoding, or graphics-driver behavior is responsible without measurements on the target device.

Compare CPU at the same received/presented frame rate and display mode: displaying more frames can itself increase CPU usage. The SDK RGB fallback still performs color conversion on the CPU, and a 4K display requires more drawing work than a 1080p display even for a 1080p source. Upload/presentation wall times are not CPU times; use the process CPU percentage to check changes rather than interpreting the v-sync wait as CPU work.

The KMS/DRM output hides SDL's mouse cursor whenever it opens the display. This does not affect a cursor embedded in the video or a cursor drawn by the Linux console.

### Download required installation files

Make sure git is installed.

```
sudo apt update
sudo apt install git
```
Clone this repository and `cd` into it.

```
git clone https://github.com/lplassman/NDI-Monitor.git && cd NDI-Monitor
```

### Install on Raspberry Pi 4 64-bit

Run this compile and install script

```
sudo bash ./easy-install-rpi4-aarch64.sh
```
Installation is now complete!


### Install on Raspberry Pi 4 32-bit

Run this compile and install script

```
sudo bash ./easy-install-rpi4-armhf.sh
```
Installation is now complete!


### Install on Raspberry Pi 3 32-bit

Run this compile and install script

```
sudo bash ./easy-install-rpi3-armhf.sh
```
Installation is now complete!



### Install on x86_64 bit (Intel/AMD)

Run this compile and install script

```
sudo bash ./easy-install-x86_64.sh
```
Installation is now complete!


### Install on generic ARM64

Compiling on generic ARM64 requires use of the NDI Advanced SDK. Due to licensing restrictions, the NDI Advanced SDK must be downloaded manually from NDI's website: [ndi.tv](https://ndi.tv)
Extract the downloaded NDI Advanced SDK .tar file and copy it to the NDI-Monitor directory on the target device. This can be achieved by using FTP, SCP, or Samba.

Compile and install

```
sudo bash ./easy-install-generic-aarch64.sh
```
Installation is now complete!


## Usage for NDI Monitor

Once the installation process is complete, it will create an executable file located at /opt/ndi_monitor/bin/ndi_monitor

The installer also creates a symlink to /usr/bin so that it can be run from a normal terminal.

Run the monitor and its web server, then open the device's IP address in a browser to select a source:

```
ndi_monitor
```

On all architectures, run from a dedicated console; the service sets `SDL_VIDEODRIVER=KMSDRM`. To run it manually, use `SDL_VIDEODRIVER=KMSDRM ndi_monitor`. The renderer requires an accelerated SDL2 KMS/DRM backend and fails rather than silently switching to CPU rendering. The legacy `--framebuffer` option has been removed. Only one source can be displayed at a time; stop it before selecting another. Shutting down clears the display.

Choose **Save for startup** while monitoring a source to restore it when the application starts. The receiver waits for the saved source to appear on the network; stopping or changing the active source does not change the saved selection. Use **Settings** to clear the saved source or edit the receiver ID, which defaults to the machine name and takes effect when the next receiver starts.

In **Settings → Idle output**, choose black (the default), or upload a PNG, JPEG, or WebP image or an MP4, MOV, WebM, or MKV video up to 256 MiB and 7680 × 4320 pixels. Supported codecs depend on the installed FFmpeg libraries. The output appears at startup, while waiting for a saved source, and after stopping a stream. Videos loop without audio; both images and video preserve their aspect ratio. The uploaded file is stored in `/opt/ndi_monitor` and replaced when another is uploaded. If it cannot be decoded, the display stays black and the error appears in settings and the service log.

The **System** page shows NDI Monitor CPU usage (100% equals one core; SDK threads are included), whole-system CPU usage from `/proc/stat`, resident memory from `/proc/self/statm`, process uptime, the NDI SDK runtime version, the detected renderer, and the active video pipeline, refreshed every two seconds. **Restart process** re-executes NDI Monitor in place, restoring the saved source and settings; if re-execution fails, the process exits so systemd's `Restart=always` starts it again.

Live streams and idle playback share one SDL display for the life of the process. Likewise, one NDI receiver is reused and reconnected to each selected source; it is recreated only when the receiver ID or video pipeline changes, or after a stream failure. Each stream gets a fresh frame synchronizer so the previous source's last frame is never shown. After each switch between them, NDI Monitor returns freed memory to the system (`malloc_trim` on glibc) and logs the resident memory, for example `Memory after stopping stream: 92.4 MiB resident`. Some growth over the first few switches is normal while the allocator and drivers warm up; resident memory that keeps rising across many switches indicates a leak.

Settings are stored in `/opt/ndi_monitor/settings.json`. On first startup, an existing `/opt/ndi_monitor/assets/presets.txt` is imported if present. The web interface (including the restart button) and settings file allow control of the receiver without authentication; restrict access to trusted networks and users.

## Install service file for starting ndi_monitor on boot

The service runs as `root` with realtime round-robin CPU scheduling at priority 50 (`CPUSchedulingPolicy=rr`, `CPUSchedulingPriority=50`) and realtime I/O priority, so display, NDI and decoder threads are not delayed by ordinary processes. `LimitRTPRIO=99` and `LimitMEMLOCK=infinity` permit realtime priorities and locked memory. The kernel's realtime throttling (`/proc/sys/kernel/sched_rt_runtime_us`, 95% by default) still reserves CPU time for other tasks such as SSH; do not disable it. The installer makes `/opt/ndi_monitor` and `settings.json` root-owned, with the settings file readable only by root.

If the service fails to start with `Failed to set up CPU scheduling: Operation not permitted`, the kernel was built with `CONFIG_RT_GROUP_SCHED` and gives services no realtime budget; remove the `CPUScheduling*` lines or grant the service's cgroup realtime runtime. Check the active policy with `chrt -p "$(pidof ndi_monitor)"`.

Because the service runs as root, a compromise of the unauthenticated web interface has full control of the device; keep it on a trusted network. The service selects SDL's KMSDRM driver; depending on the system, it may also need access to an available dedicated TTY.

```
sudo nano ./ndi_monitor.service
```
Install the service file

```
sudo cp ./ndi_monitor.service /etc/systemd/system/
sudo systemctl enable ndi_monitor.service
sudo systemctl start ndi_monitor.service
```

## Development checks

The settings tests require only the system compiler:

```
cc -Iinclude -c mjson.c -o /tmp/ndi-mjson.o
g++ -std=c++14 -Wall -Wextra -Werror -Iinclude tests/settings_test.cpp /tmp/ndi-mjson.o -o /tmp/ndi-settings-test
/tmp/ndi-settings-test
```

With SDL2 and FFmpeg development headers, the settings, upload, and source-restoration integration test uses mock NDI and display fixtures. The commands below use the `ffmpeg` executable to generate test media:

```
ffmpeg -v error -f lavfi -i color=red:s=16x16:r=4 -frames:v 1 -y /tmp/ndi-idle-test.png
ffmpeg -v error -f lavfi -i 'color=c=red@0.0:s=16x16,format=rgba' -frames:v 1 -y /tmp/ndi-idle-transparent.png
ffmpeg -v error -f lavfi -i testsrc=size=16x16:rate=4 -t 1 -c:v mpeg4 -pix_fmt yuv420p -y /tmp/ndi-idle-test.mp4
ffmpeg -v error -i /tmp/ndi-idle-test.mp4 -frames:v 1 -pix_fmt yuv420p -f rawvideo -y /tmp/ndi-idle-reference.yuv
cc -Iinclude -c mongoose.c -o /tmp/ndi-mongoose.o
g++ -std=c++14 -pthread -Iinclude $(pkg-config --cflags sdl2 libavformat libavcodec libavutil libswscale) \
  tests/settings_integration_test.cpp /tmp/ndi-mongoose.o /tmp/ndi-mjson.o \
  $(pkg-config --libs libavformat libavcodec libavutil libswscale) -o /tmp/ndi-settings-integration-test
/tmp/ndi-settings-integration-test /tmp/ndi-idle-test.png /tmp/ndi-idle-test.mp4
g++ -std=c++14 -Wall -Wextra -Werror -pthread $(pkg-config --cflags libavformat libavcodec libavutil libswscale) \
  tests/idle_media_test.cpp $(pkg-config --libs libavformat libavcodec libavutil libswscale) -o /tmp/ndi-idle-media-test
/tmp/ndi-idle-media-test /tmp/ndi-idle-test.png /tmp/ndi-idle-test.mp4 /tmp/ndi-idle-transparent.png /tmp/ndi-idle-reference.yuv
```

With the downloaded NDI SDK headers in `include/`, receiver and source-control tests use SDK and SDL output fixtures (no NDI runtime or display hardware required):

```
g++ -std=c++14 -pthread -Iinclude $(pkg-config --cflags sdl2 libavformat libavcodec libavutil libswscale) \
  tests/monitor_test.cpp mongoose.c mjson.c \
  $(pkg-config --libs libavformat libavcodec libavutil libswscale) -o /tmp/ndi-monitor-test
/tmp/ndi-monitor-test
```

The SDL texture and format-switching tests use SDL headers and a renderer fixture:

```
g++ -std=c++14 -Wall -Wextra -Werror -Iinclude $(pkg-config --cflags sdl2) \
  tests/gpu_output_test.cpp -o /tmp/ndi-gpu-output-test
/tmp/ndi-gpu-output-test
```

All builds require SDL2 and FFmpeg development files and `pkg-config`; the installer installs these dependencies. Live KMS/DRM rendering can only be verified on a machine with a supported graphics driver and an available console display.
