# CardWeb 0.2.0

A lightweight experimental text browser for M5Stack Cardputer-Adv.

## Included in this build

- Wi-Fi setup from the built-in keyboard; credentials are saved in device NVS.
- HTTP and HTTPS GET with redirects.
- Basic HTML-to-text rendering, paragraphs, headings, lists, links and image alt text.
- Link selection with Tab and activation with Enter.
- Virtual pointer moved by tilting the Cardputer-Adv (built-in IMU).
- Page scrolling and browser history.
- Password-protected local firmware updater (OTA).

This is not a full desktop browser. JavaScript, CSS layout, forms, video and actual image rendering are not implemented. Pages are shortened to fit device memory. The built-in font is ASCII-focused, so some non-English page characters can appear as question marks.

## Controls

| Key | Action |
|---|---|
| Fn + 1 | Enter URL |
| Fn + 2 | Wi-Fi settings |
| Fn + 3 | Toggle virtual mouse |
| Fn + 4 | Recenter virtual mouse |
| Tilt device | Move pointer |
| Tab | Select next link |
| Enter | Open selected link |
| Space | Click link under pointer |
| Fn + , | Scroll up |
| Fn + . | Scroll down |
| Fn + ; | Scroll up? See note below |
| Fn + / | Move forward in history |
| Fn + ` | Go back |

Arrow keys are available through the Fn layer: Fn + ; is Up, Fn + . is Down, Fn + , is Left, Fn + / is Right. In CardWeb, Left/Right navigate history and Up/Down scroll the page.

On Wi-Fi setup, enter the SSID, press Tab, enter the password, then press Enter. Use a 2.4 GHz Wi-Fi network.

## Firmware updates over Wi-Fi

After Wi-Fi connects, the home page shows the device's local IP address and the top bar shows a temporary six-digit update PIN.

1. Connect your computer/phone to the same local Wi-Fi network.
2. Open `http://DEVICE_IP/update` in a browser.
3. At the login prompt, username is `cardweb`; password is the six-digit PIN on the Cardputer.
4. Choose `firmware.bin` from the `CardWeb-firmware` Actions artifact and upload it.
5. Keep the device powered and connected until it restarts.

Use `firmware.bin` for OTA updates. Use `CardWeb-merged.bin` at offset `0x0` for first installation or full recovery. The custom partition table contains two application slots for OTA; this version must first be installed by USB using the merged image.

## Build

Each push triggers GitHub Actions. Open Actions and download the `CardWeb-firmware` artifact.

## Security and limitations

HTTPS traffic is encrypted but server certificates are not yet validated in this prototype. Do not enter passwords, payment information or other sensitive data into websites through CardWeb. Use ordinary browsing experiments on trusted networks only.

The updater is intended for a private local network. The six-digit PIN changes after each reboot. Do not expose the device's update server to the public internet.

Hardware reference: https://docs.m5stack.com/en/core/Cardputer-Adv
