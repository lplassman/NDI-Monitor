#!/usr/bin/env sh

INSTALL_DIR="/opt/ndi_monitor"
BIN_DIR="$INSTALL_DIR/bin"
ASSETS_DIR="$INSTALL_DIR/assets"
LIB_DIR="/usr/lib"

if [ ! -d "$INSTALL_DIR" ]; then
  mkdir "$INSTALL_DIR"
fi

if [ ! -d "$LIB_DIR" ]; then
  mkdir "$LIB_DIR"
fi

if [ ! -d "$BIN_DIR" ]; then
  mkdir "$BIN_DIR"
fi

if [ ! -d "$ASSETS_DIR" ]; then
  mkdir "$ASSETS_DIR"
fi


cp lib/* "$LIB_DIR"

cp build/ndi_monitor "$BIN_DIR"

cp assets/* "$ASSETS_DIR"

if [ ! -e "$INSTALL_DIR/settings.json" ]; then
  touch "$INSTALL_DIR/settings.json"
fi
chown root:root "$INSTALL_DIR" "$INSTALL_DIR/settings.json"
chmod 755 "$INSTALL_DIR"
chmod 600 "$INSTALL_DIR/settings.json"

chmod +x "$BIN_DIR/ndi_monitor"
setcap cap_net_bind_service=ep "$BIN_DIR/ndi_monitor"

#symlink to the /usr/bin directory
ln -s "$BIN_DIR/ndi_monitor" /usr/bin/