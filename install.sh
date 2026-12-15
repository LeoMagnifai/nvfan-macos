#!/bin/sh
# Starts nvfan at every boot. Run only after "sudo ./nvfan test" has worked:  sudo sh install.sh
set -e
cd "$(dirname "$0")"
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
[ -x ./nvfan ] || { echo "run sh build.sh first"; exit 1; }
mkdir -p /usr/local/bin
install -m 755 -o root -g wheel nvfan /usr/local/bin/nvfan
cat > /Library/LaunchDaemons/local.nvfan.plist <<'P'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>local.nvfan</string>
  <key>ProgramArguments</key><array><string>/usr/local/bin/nvfan</string><string>run</string></array>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><true/>
  <key>ThrottleInterval</key><integer>15</integer>
  <key>StandardOutPath</key><string>/var/log/nvfan.log</string>
  <key>StandardErrorPath</key><string>/var/log/nvfan.log</string>
</dict></plist>
P
chmod 644 /Library/LaunchDaemons/local.nvfan.plist
launchctl bootout system/local.nvfan 2>/dev/null || true
launchctl bootstrap system /Library/LaunchDaemons/local.nvfan.plist
echo "installed; log: /var/log/nvfan.log"
