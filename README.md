# CardWeb 0.3.0

A lightweight streaming text browser for M5Stack Cardputer-Adv.

## Features

- Wi-Fi setup and saved credentials (NVS).
- HTTP/HTTPS GET requests with redirects.
- Streaming HTML parsing: raw page source is not stored as one large String.
- Strips script, style, SVG, navigation chrome and other non-text sections while reading.
- Basic text rendering for headings, paragraphs, lists, links and image alt text.
- Relative link resolution and a bounded on-screen text buffer.
- Cyrillic UTF-8 is transliterated to ASCII so Russian-language text remains readable with the built-in font.
- Keyboard-controlled pointer, page scroll, Tab link selection and browser history.
- Local password-protected OTA firmware updater.

This is still a mini text browser, not a full desktop browser. JavaScript, CSS layout, login/forms, video, and actual image rendering are not implemented. Some sites may block lightweight clients or require scripts/cookies. The built-in display is 240x135, so text is shown in a narrow layout. A maximum of 1 MiB is read per response and up to 400 rendered lines are retained.

## Controls

| Key | Action |
|---|---|
| Fn + 1 | Enter URL |
| Fn + 2 | Wi-Fi settings |
| ; | Move cursor up |
| , | Move cursor left |
| . | Move cursor down |
| / | Move cursor right |
| Enter or Space | Open link at cursor |
| Tab | Jump to next link |
| Fn + 5 | Back |
| Fn + 6 | Forward |

The punctuation keys are used directly as arrows in browser mode; do not hold Fn. The cursor is a small yellow outline. It is moved only by the keyboard; the IMU is not used. Cursor movement redraws only the affected text row.

On first boot, enter the Wi-Fi SSID, press Tab, enter the password, then press Enter. Use a 2.4 GHz Wi-Fi network.

## Suggested addresses

- Wikipedia: https://en.m.wikipedia.org/wiki/Main_Page or https://ru.m.wikipedia.org/wiki/Заглавная_страница.
- Reddit: https://old.reddit.com/r/technology/ or a subreddit RSS URL ending in .rss.

The browser automatically changes a normal wikipedia.org host to its mobile subdomain and normal reddit.com links to old.reddit.com. Actual availability depends on the site's response and anti-bot rules.

The regular X/Twitter website depends heavily on JavaScript and is not expected to render as a usable timeline here. A server-rendered mirror or RSS feed may work if it responds without a bot challenge, but public mirrors change availability frequently.

## Firmware updates over Wi-Fi

After Wi-Fi connects, the home page shows the device's local IP address and the top bar shows an eight-digit temporary update PIN.

1. Connect your computer/phone to the same local Wi-Fi network.
2. Open http://DEVICE_IP/update.
3. At the login prompt, username is cardweb; password is the eight-digit PIN shown on the Cardputer.
4. Choose firmware.bin from the CardWeb-firmware GitHub Actions artifact and upload it.
5. Keep the device powered and connected until it restarts.

Use firmware.bin for OTA updates. Use CardWeb-merged.bin at offset 0x0 for first installation or full recovery. CardWeb 0.3.0 uses the custom dual-slot partition table, so the first installation of this version must be done through USB.

## Build

Each push triggers GitHub Actions. Open the Actions tab and download the CardWeb-firmware artifact.

## Security

HTTPS traffic is encrypted but server certificates are not yet validated in this prototype. Do not enter passwords, payment information or other sensitive data into websites through CardWeb. Use ordinary browsing experiments on trusted networks only.

The OTA updater is intended for a private local network. The eight-digit PIN changes after each reboot. Do not expose the device's update server to the public internet.

Hardware reference: https://docs.m5stack.com/en/core/Cardputer-Adv
