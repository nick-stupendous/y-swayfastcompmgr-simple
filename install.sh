#!/bin/sh
set -e
mkdir -p ~/.config/sway ~/.config/waybar
cp config/sway/config ~/.config/sway/config
[ -f config/sway/status.sh ] && cp config/sway/status.sh ~/.config/sway/status.sh && chmod +x ~/.config/sway/status.sh
cp config/waybar/config.jsonc config/waybar/style.css ~/.config/waybar/
sudo cp scripts/stfar2l /usr/local/bin/stfar2l && sudo chmod +x /usr/local/bin/stfar2l
echo "Installed configs and stfar2l. Apply sway-patch/sway-labwc-buttons.patch onto Sway 1.11 and compile freeway-ui/mu_desktop.c."
