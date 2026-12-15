#!/bin/sh
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
launchctl bootout system/local.nvfan 2>/dev/null
sleep 3
/usr/local/bin/nvfan auto
rm -f /Library/LaunchDaemons/local.nvfan.plist /usr/local/bin/nvfan
echo "removed"
