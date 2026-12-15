nvfan — a tool for controlling the fans of Nvidia 5000-series graphics cards (it should also work on Nvidia cards from the 2000/1600 series and later, though functionality is not guaranteed) on macOS.

1. Open Terminal and run the following command (if you haven't already): xcode-select --install
2. Open Terminal within the folder containing the extracted nvfan-macos files and run: sh build.sh
3. To launch the utility, run the following in Terminal: sudo sh install.sh

To uninstall:                 sudo sh uninstall.sh
To restore automatic mode:    sudo ./nvfan auto
(if the service is installed, remove it first; otherwise, it will override the fan speed again)

Service log:                  /var/log/nvfan.log

Fan curve: below 20°C — automatic mode (card-controlled) / fans stopped completely; 20–40°C — 30%;
50°C — 40%; 60°C — 55%; 70°C — 75%; 80°C and above — 100%.
To modify the curve, edit nvfan.c (under CURVE), then run sh build.sh and sudo sh install.sh again.

This utility was tested on a Zotac RTX 5070 Ti Solid SFF graphics card. If the fans behave oddly, uninstall this utility immediately.

Created by Vladimir "Magnifai" Rustamov and developed on the Claude Platform (Model: Sonnet 5.5) in December 2026.