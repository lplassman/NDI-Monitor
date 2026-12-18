# NDI Monitor

NDI Monitor connects to a Full NDI stream using the native NDI SDK. All builds present video through an accelerated SDL2 KMS/DRM renderer by default.

## Features
- Manage NDI sources using the integrated web server
- Save a source to restore on startup and configure the NDI receiver ID
- Display black or an uploaded image or looping video when no source is selected
- Direct SDK capture with GPU-scaled KMS/DRM output
- Uses the latest version of NDI - NDI 6


### Display requirements

No external player, X11, or Wayland dependency is required. The NDI SDK provides stream decoding and FFmpeg libraries decode idle media. Audio playback is not supported.

All builds use SDL2's KMS/DRM video driver and an accelerated, vertical-sync renderer. They require an SDL2 package built with KMS/DRM support, a compatible Linux graphics driver with KMS enabled, access to the primary DRM device (normally through the `video` group), and exclusive use of the display. On Raspberry Pi, enable the KMS graphics driver; legacy framebuffer-only configurations cannot use this renderer. The installer includes `libsdl2-2.0-0`, `libgl1-mesa-dri`, and `libgbm1`.

The receiver requests UYVY for video without alpha and uploads it to a streaming SDL UYVY texture. NDI delivers sources with alpha as BGRA, which uses a BGRA texture with blending disabled, as before. Frames are copied to the display thread before upload, and SDL or the graphics driver may perform format conversion if UYVY textures are not natively supported. NDI decoding and frame transfers still use CPU/memory bandwidth.

For idle video, common 8-bit YUV420 frames are uploaded directly to a planar YUV texture when the accelerated renderer advertises support, avoiding CPU conversion to BGRA. Other pixel formats or color matrices, and framebuffer output, still require CPU conversion. FFmpeg automatically selects multiple decoder threads when the codec and system support them; the service log reports the selected count and threading mode. Decoding remains CPU-based, and multiple threads can increase memory use, startup latency, and total CPU usage. Some codecs cannot decode in parallel.

Run on a dedicated console without a desktop: KMS/DRM takes control of the display and cannot share it with a desktop compositor. Video is scaled with nearest-neighbor sampling to fit the active mode, preserving the NDI picture aspect ratio with black bars where necessary. The renderer requests vertical synchronization; actual latency still depends on the sender, network, SDK, and display. The optional fbdev output requires a writable framebuffer with packed true-color 16-, 24-, or 32-bit pixels; configure its display resolution before starting. Its writes are not synchronized to vertical blank.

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

On all architectures, run from a dedicated console; the service sets `SDL_VIDEODRIVER=KMSDRM`. To run it manually, use `SDL_VIDEODRIVER=KMSDRM ndi_monitor`. The renderer requires an accelerated SDL2 KMS/DRM backend and fails rather than silently switching to CPU rendering. Use `ndi_monitor --framebuffer /dev/fb0` to explicitly select the legacy fbdev output. Only one source can be displayed at a time; stop it before selecting another. Shutting down clears the display.

Choose **Save for startup** while monitoring a source to restore it when the application starts. The receiver waits for the saved source to appear on the network; stopping or changing the active source does not change the saved selection. Use **Settings** to clear the saved source or edit the receiver ID, which defaults to the machine name and takes effect when the next receiver starts.

In **Settings → Idle output**, choose black (the default), or upload a PNG, JPEG, or WebP image or an MP4, MOV, WebM, or MKV video up to 256 MiB and 7680 × 4320 pixels. Supported codecs depend on the installed FFmpeg libraries. The output appears at startup, while waiting for a saved source, and after stopping a stream. Videos loop without audio; both images and video preserve their aspect ratio. The uploaded file is stored in `/opt/ndi_monitor` and replaced when another is uploaded. If it cannot be decoded, the display stays black and the error appears in settings and the service log.

Settings are stored in `/opt/ndi_monitor/settings.json`. On first startup, an existing `/opt/ndi_monitor/assets/presets.txt` is imported if present. The web interface and settings file allow control of the receiver without authentication; restrict access to trusted networks and users.

## Install service file for starting ndi_monitor on boot

By default this service runs as the `ndi` user with supplementary `video` group access to DRM or framebuffer devices. Create that user or customize it before installing. The service must be able to replace its settings file atomically. If the `ndi` user did not exist when running the installer, configure permissions after creating it:

```
sudo chgrp "$(id -gn ndi)" /opt/ndi_monitor
sudo chmod 1775 /opt/ndi_monitor
sudo chown ndi /opt/ndi_monitor/settings.json
sudo chmod 600 /opt/ndi_monitor/settings.json
```

The sticky bit prevents the service user from replacing the root-owned installation directories. For a customized service user, substitute that user and its primary group. Run manual instances as the same user, or restore ownership after running as another user. The service selects SDL's KMSDRM driver; depending on the system, it may also need access to an available dedicated TTY. Use `--framebuffer /dev/fb1` in `ExecStart` to use fbdev instead:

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

The fbdev tests need only the system compiler and Linux headers:

```
g++ -std=c++14 -Wall -Wextra -Werror -Iinclude tests/framebuffer_test.cpp -o /tmp/ndi-framebuffer-test
/tmp/ndi-framebuffer-test
```

With the downloaded NDI SDK headers in `include/`, receiver and source-control tests use SDK, SDL output, and framebuffer fixtures (no NDI runtime or display hardware required):

```
g++ -std=c++14 -pthread -Iinclude $(pkg-config --cflags sdl2 libavformat libavcodec libavutil libswscale) \
  tests/monitor_test.cpp mongoose.c mjson.c -Wl,--wrap=open,--wrap=close,--wrap=ioctl,--wrap=mmap,--wrap=munmap \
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
