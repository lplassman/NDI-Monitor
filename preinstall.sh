#!/usr/bin/env sh

set -eu

apt-get update

#install prerequisites
apt-get -y install --no-install-recommends build-essential avahi-daemon avahi-discover avahi-utils libssl-dev libconfig++-dev g++ curl libsdl2-dev libsdl2-2.0-0 libgl1-mesa-dri libgbm1 libavformat-dev libavcodec-dev libavutil-dev libswscale-dev pkg-config

