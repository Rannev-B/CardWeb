#include <M5Cardputer.h>

// CardWeb 0.1.0 — display and keyboard prototype.
// This version does not connect to Wi-Fi or load web pages yet.

String address;
String pageMessage = "Welcome to CardWeb!";
bool addressMode = true;

void drawBrowser() {
    auto &display = M5Cardputer.Display;
    const int w = display.width();
    const int h = display.height();

    display.fillScreen(TFT_BLACK);

    // Header
    display.fillRect(0, 0, w, 24, 0x18E3);
    display.setTextSize(1);
    display.setTextColor(TFT_WHITE, 0x18E3);
    display.drawString("CardWeb", 7, 7);
    display.drawString("0.1", w - 30, 7);

    // Address field
    display.fillRoundRect(5, 29, w - 10, 25, 5, 0x2124);
    display.drawRoundRect(5, 29, w - 10, 25, 5, 0x5DDF);
    display.setTextColor(TFT_WHITE, 0x2124);

    String shownAddress = address;
    if (shownAddress.length() > 27) {
        shownAddress = shownAddress.substring(shownAddress.length() - 27);
    }
    if (shownAddress.length() == 0) {
        shownAddress = "Enter website...";
    }
    display.drawString(shownAddress, 10, 37);

    // Page area
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString("BROWSER", 8, 65);
    display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    display.drawString(pageMessage, 8, 84);

    // Footer
    display.drawFastHLine(5, h - 23, w - 10, 0x4208);
    display.setTextColor(TFT_CYAN, TFT_BLACK);
    display.drawString(addressMode ? "URL INPUT" : "READY", 8, h - 16);
    display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    display.drawString("ENTER: GO", w - 80, h - 16);
}

void setup() {
    auto cfg = M5.config();
    M5Cardputer.begin(cfg, true);

    M5Cardputer.Display.setRotation(0);
    M5Cardputer.Display.setBrightness(180);

    Serial.begin(115200);
    Serial.println("CardWeb 0.1.0 started");

    drawBrowser();
}

void loop() {
    M5Cardputer.update();

    if (M5Cardputer.Keyboard.isChange() &&
        M5Cardputer.Keyboard.isPressed()) {
        auto status = M5Cardputer.Keyboard.keysState();

        for (auto c : status.word) {
            if (address.length() < 100) {
                address += c;
            }
        }

        if (status.del && address.length() > 0) {
            address.remove(address.length() - 1);
        }

        if (status.enter && address.length() > 0) {
            addressMode = false;
            pageMessage = "Wi-Fi and HTML are next";
            Serial.print("Requested URL: ");
            Serial.println(address);
        }

        drawBrowser();
    }

    delay(10);
}
