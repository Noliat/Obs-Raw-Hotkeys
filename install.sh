#!/bin/sh
# Rode como usuário normal, depois de compilar.
set -e
cd "$(dirname "$0")"
# remove o modo antigo (serviço sempre ligado)
sudo systemctl disable --now obs-raw-hotkeys.service 2>/dev/null || true
sudo install -Dm644 obs-raw-hotkeys.socket /etc/systemd/system/obs-raw-hotkeys.socket
sudo install -Dm755 build/obs-raw-hotkeysd /usr/local/bin/obs-raw-hotkeysd
sudo install -Dm644 obs-raw-hotkeys.service /etc/systemd/system/obs-raw-hotkeys.service
if [ ! -e /etc/obs-raw-hotkeys.conf ]; then
	sed "s/@UID@/$(id -u)/" obs-raw-hotkeys.conf | sudo tee /etc/obs-raw-hotkeys.conf >/dev/null
fi
install -Dm755 build/obs-raw-hotkeys.so "$HOME/.config/obs-studio/plugins/obs-raw-hotkeys/bin/64bit/obs-raw-hotkeys.so"
sudo systemctl daemon-reload
sudo systemctl enable obs-raw-hotkeys.socket
sudo systemctl restart obs-raw-hotkeys.socket
systemctl --no-pager status obs-raw-hotkeys.socket
