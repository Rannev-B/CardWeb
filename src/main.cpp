#include <M5Cardputer.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <Update.h>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <cmath>

static const char *APP_VERSION = "0.2.0";
static const uint8_t NO_LINK = 255;
static const int PAGE_WIDTH_CHARS = 38;
static const int MAX_PAGE_LINES = 180;
static const int MAX_PAGE_LINKS = 48;
static const size_t MAX_RESPONSE_BYTES = 22000;
static const int CONTENT_Y = 38;
static const int LINE_HEIGHT = 10;
static const int VISIBLE_LINES = 7;

enum ScreenMode {
    SCREEN_BROWSER,
    SCREEN_ADDRESS,
    SCREEN_WIFI_SSID,
    SCREEN_WIFI_PASS,
    SCREEN_CONNECTING
};

struct PageLine {
    String text;
    uint8_t linkAt[40];

    PageLine() {
        memset(linkAt, NO_LINK, sizeof(linkAt));
    }
};

struct PageLink {
    String url;
    int line;
    int column;
};

Preferences preferences;
WebServer updateServer(80);

ScreenMode screenMode = SCREEN_BROWSER;
std::vector<PageLine> pageLines;
std::vector<PageLink> pageLinks;

String savedSsid;
String savedPassword;
String wifiSsidInput;
String wifiPasswordInput;
String addressInput;
String currentUrl;
String statusMessage = "Ready";
String otaPin;

String historyItems[8];
int historyCount = 0;
int historyIndex = -1;

int scrollOffset = 0;
int selectedLink = -1;
bool mouseEnabled = true;
bool otaServerStarted = false;
bool otaUploadSucceeded = false;
bool otaUploadFailed = false;
bool pageTruncated = false;
bool firstImuSample = true;

float mouseX = 120.0f;
float mouseY = 75.0f;
float imuBaseX = 0.0f;
float imuBaseY = 0.0f;

unsigned long wifiStartedAt = 0;
unsigned long lastMouseUpdate = 0;
unsigned long lastScreenDraw = 0;

static void drawBrowser();

static void addPageLine() {
    if ((int)pageLines.size() >= MAX_PAGE_LINES) {
        pageTruncated = true;
        return;
    }
    pageLines.emplace_back();
}

static void clearPage() {
    pageLines.clear();
    pageLinks.clear();
    pageTruncated = false;
    scrollOffset = 0;
    selectedLink = -1;
    addPageLine();
}

static void appendPageChar(char c, int linkId = -1) {
    if (pageLines.empty()) addPageLine();
    if (pageLines.empty() || (int)pageLines.size() >= MAX_PAGE_LINES) {
        pageTruncated = true;
        return;
    }

    if (c == '\r') return;
    if (c == '\n') {
        if (pageLines.back().text.length() > 0) addPageLine();
        return;
    }
    if (c == '\t') c = ' ';
    if ((uint8_t)c < 32) return;
    if ((uint8_t)c > 126) c = '?';

    PageLine &line = pageLines.back();
    if (c == ' ' && line.text.length() == 0) return;

    if ((int)line.text.length() >= PAGE_WIDTH_CHARS) {
        addPageLine();
        if (pageLines.empty() || pageTruncated) return;
        if (c == ' ') return;
    }

    PageLine &target = pageLines.back();
    int pos = target.text.length();
    if (pos >= PAGE_WIDTH_CHARS) return;
    target.text += c;
    target.linkAt[pos] = (linkId >= 0 && linkId < MAX_PAGE_LINKS)
                             ? (uint8_t)linkId
                             : NO_LINK;
}

static void appendPageText(const String &text, int linkId = -1) {
    for (size_t i = 0; i < text.length(); ++i) {
        appendPageChar(text[i], linkId);
    }
}

static void appendPageNewline() {
    if (!pageLines.empty() && pageLines.back().text.length() > 0) {
        addPageLine();
    }
}

static void appendPlainLine(const String &text) {
    appendPageText(text);
    appendPageNewline();
}

static String lowerCopy(String value) {
    value.toLowerCase();
    return value;
}

static String normalizedUrl(String value) {
    value.trim();
    value.replace(" ", "%20");
    if (value.length() == 0) return value;

    String lower = lowerCopy(value);
    if (!lower.startsWith("http://") && !lower.startsWith("https://")) {
        value = "https://" + value;
    }
    return value;
}

static String getOrigin(const String &url) {
    int scheme = url.indexOf("://");
    if (scheme < 0) return "";
    int hostEnd = url.indexOf('/', scheme + 3);
    if (hostEnd < 0) return url;
    return url.substring(0, hostEnd);
}

static String resolveHref(const String &baseUrl, String href) {
    href.trim();
    String lower = lowerCopy(href);
    if (href.length() == 0 || href.startsWith("#") ||
        lower.startsWith("javascript:") || lower.startsWith("mailto:")) {
        return "";
    }

    if (lower.startsWith("http://") || lower.startsWith("https://")) {
        return href;
    }

    int schemeEnd = baseUrl.indexOf("://");
    String scheme = (schemeEnd > 0) ? baseUrl.substring(0, schemeEnd) : "https";
    String origin = getOrigin(baseUrl);

    if (href.startsWith("//")) return scheme + ":" + href;
    if (href.startsWith("/")) return origin + href;

    String cleanBase = baseUrl;
    int hashAt = cleanBase.indexOf('#');
    if (hashAt >= 0) cleanBase.remove(hashAt);
    int queryAt = cleanBase.indexOf('?');
    if (queryAt >= 0) cleanBase.remove(queryAt);

    int lastSlash = cleanBase.lastIndexOf('/');
    if (lastSlash < schemeEnd + 3) return origin + "/" + href;
    return cleanBase.substring(0, lastSlash + 1) + href;
}

static String extractAttribute(const String &tag, const char *attribute) {
    String lower = tag;
    lower.toLowerCase();
    String key = String(attribute);
    key.toLowerCase();

    int p = lower.indexOf(key);
    if (p < 0) return "";
    p += key.length();

    while (p < (int)tag.length() && tag[p] == ' ') ++p;
    if (p >= (int)tag.length() || tag[p] != '=') return "";
    ++p;
    while (p < (int)tag.length() && tag[p] == ' ') ++p;
    if (p >= (int)tag.length()) return "";

    char quote = tag[p];
    if (quote == '"' || quote == '\'') {
        int end = tag.indexOf(quote, p + 1);
        if (end < 0) return "";
        return tag.substring(p + 1, end);
    }

    int end = p;
    while (end < (int)tag.length() && tag[end] != ' ' && tag[end] != '>') ++end;
    return tag.substring(p, end);
}

static char decodeEntity(const String &entity) {
    String e = lowerCopy(entity);
    if (e == "amp") return '&';
    if (e == "lt") return '<';
    if (e == "gt") return '>';
    if (e == "quot") return '"';
    if (e == "apos" || e == "#39") return '\'';
    if (e == "nbsp") return ' ';
    if (e == "copy") return '*';

    if (e.startsWith("#")) {
        long value = 0;
        if (e.length() > 2 && e[1] == 'x') {
            value = strtol(e.substring(2).c_str(), nullptr, 16);
        } else {
            value = strtol(e.substring(1).c_str(), nullptr, 10);
        }
        if (value >= 32 && value <= 126) return (char)value;
        if (value == 160) return ' ';
    }
    return '?';
}

static bool isBlockTag(const String &name) {
    return name == "br" || name == "p" || name == "div" ||
           name == "li" || name == "h1" || name == "h2" ||
           name == "h3" || name == "h4" || name == "h5" ||
           name == "h6" || name == "tr" || name == "section" ||
           name == "article" || name == "blockquote" ||
           name == "hr" || name == "pre";
}

static void parseHtml(const String &html, const String &baseUrl) {
    clearPage();

    bool skipScript = false;
    bool skipStyle = false;
    bool skipHead = false;
    int activeLink = -1;
    bool lastWasSpace = false;

    for (size_t i = 0; i < html.length() && !pageTruncated; ) {
        char c = html[i];

        if (c == '<') {
            int end = html.indexOf('>', i + 1);
            if (end < 0) {
                appendPageChar('<', activeLink);
                ++i;
                continue;
            }

            String tag = html.substring(i + 1, end);
            String trimmed = tag;
            trimmed.trim();
            String lower = lowerCopy(trimmed);
            bool closing = lower.startsWith("/");
            String name = lower;
            if (closing) name.remove(0, 1);

            int split = name.indexOf(' ');
            if (split >= 0) name.remove(split);
            if (name.endsWith("/")) name.remove(name.length() - 1);

            if (name == "head") {
                skipHead = !closing;
                i = end + 1;
                continue;
            }
            if (name == "script") {
                skipScript = !closing;
                i = end + 1;
                continue;
            }
            if (name == "style") {
                skipStyle = !closing;
                i = end + 1;
                continue;
            }
            if (skipScript || skipStyle || skipHead) {
                i = end + 1;
                continue;
            }

            if (name == "a") {
                if (closing) {
                    activeLink = -1;
                } else if ((int)pageLinks.size() < MAX_PAGE_LINKS) {
                    String href = resolveHref(baseUrl, extractAttribute(tag, "href"));
                    if (href.length() > 0) {
                        PageLink link;
                        link.url = href;
                        link.line = pageLines.empty() ? 0 : (int)pageLines.size() - 1;
                        link.column = pageLines.empty() ? 0 : pageLines.back().text.length();
                        pageLinks.push_back(link);
                        activeLink = (int)pageLinks.size() - 1;
                    }
                }
            }

            if (!closing && name == "img") {
                String alt = extractAttribute(tag, "alt");
                appendPageText(alt.length() ? "[" + alt + "]" : "[image]", activeLink);
            }

            if (isBlockTag(name)) {
                if (name == "li" && !closing) {
                    appendPageNewline();
                    appendPageText("* ", activeLink);
                } else {
                    appendPageNewline();
                }
            }

            i = end + 1;
            lastWasSpace = false;
            continue;
        }

        if (skipScript || skipStyle || skipHead) {
            ++i;
            continue;
        }

        if (c == '&') {
            int semi = html.indexOf(';', i + 1);
            if (semi > 0 && semi - (int)i <= 12) {
                String entity = html.substring(i + 1, semi);
                char decoded = decodeEntity(entity);
                if (decoded != ' ' || !lastWasSpace) {
                    appendPageChar(decoded, activeLink);
                }
                lastWasSpace = (decoded == ' ');
                i = semi + 1;
                continue;
            }
        }

        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            if (!lastWasSpace && !pageLines.empty() &&
                pageLines.back().text.length() > 0) {
                appendPageChar(' ', activeLink);
            }
            lastWasSpace = true;
        } else {
            appendPageChar(c, activeLink);
            lastWasSpace = false;
        }
        ++i;
    }

    while (!pageLines.empty() && pageLines.back().text.length() == 0 &&
           pageLines.size() > 1) {
        pageLines.pop_back();
    }
    if (pageLines.empty()) addPageLine();
    scrollOffset = 0;
    selectedLink = pageLinks.empty() ? -1 : 0;
}

static void addHistory(const String &url) {
    if (historyIndex >= 0 && historyIndex < historyCount - 1) {
        historyCount = historyIndex + 1;
    }

    if (historyCount >= 8) {
        for (int i = 1; i < 8; ++i) historyItems[i - 1] = historyItems[i];
        historyCount = 7;
        if (historyIndex > 0) --historyIndex;
    }

    historyItems[historyCount] = url;
    historyIndex = historyCount;
    ++historyCount;
}

static void showErrorPage(const String &message) {
    clearPage();
    appendPlainLine("CardWeb could not load this page.");
    appendPlainLine("");
    appendPlainLine(message);
    appendPlainLine("");
    appendPlainLine("Check the Wi-Fi connection and URL.");
    statusMessage = "Load error";
    scrollOffset = 0;
}

static bool loadUrl(String url, bool remember = true) {
    if (WiFi.status() != WL_CONNECTED) {
        showErrorPage("Wi-Fi is not connected.");
        return false;
    }

    url = normalizedUrl(url);
    if (url.length() == 0) return false;

    statusMessage = "Loading...";
    clearPage();
    appendPlainLine("Connecting to");
    appendPlainLine(url);
    drawBrowser();

    HTTPClient http;
    WiFiClient plainClient;
    WiFiClientSecure secureClient;

    http.setConnectTimeout(12000);
    http.setTimeout(15000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setRedirectLimit(5);
    http.setUserAgent("CardWeb/0.2 mini-browser");

    bool started = false;
    if (lowerCopy(url).startsWith("https://")) {
        // TLS encryption is enabled, but certificates are not validated yet.
        // Do not enter passwords or other sensitive information in this build.
        secureClient.setInsecure();
        started = http.begin(secureClient, url);
    } else {
        started = http.begin(plainClient, url);
    }

    if (!started) {
        showErrorPage("Could not start HTTP client.");
        drawBrowser();
        return false;
    }

    http.addHeader("Accept-Encoding", "identity");
    int code = http.GET();
    if (code < 200 || code >= 400) {
        http.end();
        showErrorPage("HTTP status: " + String(code));
        drawBrowser();
        return false;
    }

    String body;
    body.reserve(MAX_RESPONSE_BYTES + 32);
    WiFiClient *stream = http.getStreamPtr();
    bool truncated = false;
    unsigned long lastDataAt = millis();

    while ((http.connected() || stream->available()) &&
           millis() - lastDataAt < 4000) {
        while (stream->available()) {
            int value = stream->read();
            if (value < 0) break;
            lastDataAt = millis();
            if (body.length() < MAX_RESPONSE_BYTES) {
                body += (char)value;
            } else {
                truncated = true;
                break;
            }
        }
        if (truncated) break;
        delay(1);
    }

    http.end();

    if (body.length() == 0) {
        showErrorPage("The server returned an empty page.");
        drawBrowser();
        return false;
    }

    String prefix = lowerCopy(body.substring(0, 300));
    bool looksLikeHtml = prefix.indexOf("<html") >= 0 ||
                         prefix.indexOf("<!doctype") >= 0 ||
                         prefix.indexOf("<body") >= 0 ||
                         body.indexOf("</") >= 0;

    if (looksLikeHtml) {
        parseHtml(body, url);
    } else {
        clearPage();
        appendPageText(body);
    }

    if (pageLines.empty()) addPageLine();
    if (truncated || pageTruncated) {
        appendPageNewline();
        appendPlainLine("[Page shortened to fit device memory]");
    }

    currentUrl = url;
    if (remember) addHistory(url);
    statusMessage = "Loaded";
    scrollOffset = 0;
    drawBrowser();
    return true;
}

static void navigateBack() {
    if (historyIndex > 0) {
        --historyIndex;
        loadUrl(historyItems[historyIndex], false);
    }
}

static void navigateForward() {
    if (historyIndex >= 0 && historyIndex + 1 < historyCount) {
        ++historyIndex;
        loadUrl(historyItems[historyIndex], false);
    }
}

static void drawPageLine(int lineIndex, int y) {
    if (lineIndex < 0 || lineIndex >= (int)pageLines.size()) return;
    PageLine &line = pageLines[lineIndex];

    int i = 0;
    while (i < (int)line.text.length()) {
        uint8_t linkId = line.linkAt[i];
        int end = i + 1;
        while (end < (int)line.text.length() && line.linkAt[end] == linkId) ++end;

        String part = line.text.substring(i, end);
        uint16_t color = (linkId == NO_LINK) ? TFT_WHITE : TFT_CYAN;
        if (selectedLink >= 0 && linkId == (uint8_t)selectedLink) {
            color = TFT_YELLOW;
        }
        M5Cardputer.Display.setTextColor(color, TFT_BLACK);
        M5Cardputer.Display.drawString(part, 5 + i * 6, y);
        i = end;
    }
}

static int linkUnderMouse() {
    int row = ((int)mouseY - CONTENT_Y) / LINE_HEIGHT;
    int column = ((int)mouseX - 5) / 6;
    if (row < 0 || row >= VISIBLE_LINES || column < 0 ||
        column >= PAGE_WIDTH_CHARS) return -1;

    int lineIndex = scrollOffset + row;
    if (lineIndex < 0 || lineIndex >= (int)pageLines.size()) return -1;
    uint8_t id = pageLines[lineIndex].linkAt[column];
    return id == NO_LINK ? -1 : (int)id;
}

static void drawBrowser() {
    auto &display = M5Cardputer.Display;
    const int w = display.width();
    const int h = display.height();

    display.fillScreen(TFT_BLACK);
    display.setTextSize(1);

    display.fillRect(0, 0, w, 15, 0x18E3);
    display.setTextColor(TFT_WHITE, 0x18E3);
    display.drawString("CardWeb " + String(APP_VERSION), 5, 3);

    if (otaPin.length()) {
        display.setTextColor(TFT_YELLOW, 0x18E3);
        display.drawString("PIN " + otaPin, w - 66, 3);
    }

    display.fillRoundRect(4, 17, w - 8, 17, 3, 0x2124);
    display.drawRoundRect(4, 17, w - 8, 17, 3, 0x5DDF);
    display.setTextColor(TFT_WHITE, 0x2124);
    String shownUrl = currentUrl;
    if (shownUrl.length() == 0) shownUrl = "CardWeb home - Fn+1 for URL";
    if (shownUrl.length() > 37) shownUrl = shownUrl.substring(shownUrl.length() - 37);
    display.drawString(shownUrl, 8, 21);

    int maxScroll = max(0, (int)pageLines.size() - VISIBLE_LINES);
    scrollOffset = constrain(scrollOffset, 0, maxScroll);

    for (int row = 0; row < VISIBLE_LINES; ++row) {
        drawPageLine(scrollOffset + row, CONTENT_Y + row * LINE_HEIGHT);
    }

    if (mouseEnabled) {
        display.fillTriangle((int)mouseX, (int)mouseY,
                             (int)mouseX + 7, (int)mouseY + 9,
                             (int)mouseX + 1, (int)mouseY + 7,
                             TFT_YELLOW);
    }

    display.drawFastHLine(4, h - 17, w - 8, 0x4208);
    display.setTextColor(TFT_CYAN, TFT_BLACK);
    display.drawString("F1 URL F2 WIFI F3 MOUSE TAB LINK", 5, h - 12);
}

static void drawInputScreen() {
    auto &display = M5Cardputer.Display;
    int w = display.width();

    display.fillScreen(TFT_BLACK);
    display.fillRect(0, 0, w, 17, 0x18E3);
    display.setTextColor(TFT_WHITE, 0x18E3);
    display.drawString("CardWeb " + String(APP_VERSION), 5, 4);

    if (screenMode == SCREEN_ADDRESS) {
        display.setTextColor(TFT_CYAN, TFT_BLACK);
        display.drawString("Enter website address:", 8, 34);
        display.fillRoundRect(6, 51, w - 12, 24, 4, 0x2124);
        display.drawRoundRect(6, 51, w - 12, 24, 4, TFT_CYAN);
        display.setTextColor(TFT_WHITE, 0x2124);
        String shown = addressInput;
        if (shown.length() > 35) shown = shown.substring(shown.length() - 35);
        display.drawString(shown, 10, 59);
        display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        display.drawString("Enter = open   Esc = cancel", 8, 91);
        display.drawString("HTTPS supported; prototype TLS", 8, 105);
    } else {
        display.setTextColor(TFT_CYAN, TFT_BLACK);
        display.drawString("Wi-Fi setup (2.4 GHz)", 8, 31);

        display.setTextColor(TFT_WHITE, TFT_BLACK);
        display.drawString("Network name (SSID)", 8, 49);
        display.fillRoundRect(6, 61, w - 12, 20, 4, 0x2124);
        display.drawRoundRect(6, 61, w - 12, 20, 4,
                             screenMode == SCREEN_WIFI_SSID ? TFT_CYAN : 0x5DDF);
        display.setTextColor(TFT_WHITE, 0x2124);
        String shownSsid = wifiSsidInput;
        if (shownSsid.length() > 34) shownSsid = shownSsid.substring(shownSsid.length() - 34);
        display.drawString(shownSsid, 10, 67);

        display.setTextColor(TFT_WHITE, TFT_BLACK);
        display.drawString("Password", 8, 87);
        display.fillRoundRect(6, 99, w - 12, 20, 4, 0x2124);
        display.drawRoundRect(6, 99, w - 12, 20, 4,
                             screenMode == SCREEN_WIFI_PASS ? TFT_CYAN : 0x5DDF);
        display.setTextColor(TFT_WHITE, 0x2124);
        String masked;
        for (size_t i = 0; i < wifiPasswordInput.length() && i < 34; ++i) masked += '*';
        display.drawString(masked, 10, 105);
    }

    display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    if (screenMode == SCREEN_WIFI_SSID || screenMode == SCREEN_WIFI_PASS) {
        display.drawString("Tab: next field  Enter: connect", 8, 123);
    }
}

static void drawConnecting() {
    auto &display = M5Cardputer.Display;
    display.fillScreen(TFT_BLACK);
    display.fillRect(0, 0, display.width(), 18, 0x18E3);
    display.setTextColor(TFT_WHITE, 0x18E3);
    display.drawString("CardWeb - Wi-Fi", 5, 4);
    display.setTextColor(TFT_CYAN, TFT_BLACK);
    display.drawString("Connecting to:", 8, 43);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString(wifiSsidInput, 8, 60);
    display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    display.drawString("Please wait...", 8, 86);
}

static void drawCurrentScreen() {
    if (screenMode == SCREEN_BROWSER) drawBrowser();
    else if (screenMode == SCREEN_CONNECTING) drawConnecting();
    else drawInputScreen();
}

static void calibrateMouse() {
    M5.Imu.update();
    m5::imu_data_t data = M5.Imu.getImuData();
    imuBaseX = data.accel.x;
    imuBaseY = data.accel.y;
    mouseX = 120.0f;
    mouseY = 75.0f;
    firstImuSample = false;
    statusMessage = "Mouse centered";
    drawCurrentScreen();
}

static void updateMouse() {
    if (!mouseEnabled || screenMode != SCREEN_BROWSER) return;
    if (millis() - lastMouseUpdate < 35) return;
    lastMouseUpdate = millis();

    M5.Imu.update();
    m5::imu_data_t data = M5.Imu.getImuData();

    if (firstImuSample) {
        imuBaseX = data.accel.x;
        imuBaseY = data.accel.y;
        firstImuSample = false;
        return;
    }

    float targetX = 120.0f + (data.accel.y - imuBaseY) * 85.0f;
    float targetY = 75.0f + (data.accel.x - imuBaseX) * 85.0f;
    targetX = constrain(targetX, 2.0f, 237.0f);
    targetY = constrain(targetY, (float)CONTENT_Y, 112.0f);

    if (fabsf(targetX - mouseX) > 1.5f || fabsf(targetY - mouseY) > 1.5f) {
        mouseX = targetX;
        mouseY = targetY;
        if (millis() - lastScreenDraw > 55) {
            drawBrowser();
            lastScreenDraw = millis();
        }
    }
}

static bool otaAuthorized() {
    return updateServer.authenticate("cardweb", otaPin.c_str());
}

static void startOtaServer() {
    if (otaServerStarted) return;

    uint32_t code = esp_random() % 90000000UL + 10000000UL;
    otaPin = String(code);

    updateServer.on("/", HTTP_GET, []() {
        if (!otaAuthorized()) {
            updateServer.requestAuthentication();
            return;
        }
        String page =
            "<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>CardWeb</title></head><body style='font-family:sans-serif;max-width:560px;margin:40px auto;padding:16px'>"
            "<h2>CardWeb " + String(APP_VERSION) + "</h2>"
            "<p>Device is online. Use the firmware update page to install a new build.</p>"
            "<p><a href='/update'>Open firmware updater</a></p></body></html>";
        updateServer.send(200, "text/html", page);
    });

    updateServer.on("/update", HTTP_GET, []() {
        if (!otaAuthorized()) {
            updateServer.requestAuthentication();
            return;
        }
        String page =
            "<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>CardWeb OTA</title></head><body style='font-family:sans-serif;max-width:560px;margin:40px auto;padding:16px'>"
            "<h2>CardWeb firmware update</h2>"
            "<p>Select <b>firmware.bin</b> from the CardWeb-firmware artifact.</p>"
            "<form method='POST' action='/update' enctype='multipart/form-data'>"
            "<input type='file' name='firmware' accept='.bin' required><br><br>"
            "<button type='submit'>Install update</button></form>"
            "<p>Keep the device powered and connected to Wi-Fi while updating.</p></body></html>";
        updateServer.send(200, "text/html", page);
    });

    updateServer.on("/update", HTTP_POST,
        []() {
            if (!otaAuthorized()) {
                updateServer.requestAuthentication();
                return;
            }
            if (otaUploadSucceeded && !otaUploadFailed && !Update.hasError()) {
                updateServer.send(200, "text/plain", "Update installed. CardWeb is restarting.");
                delay(700);
                ESP.restart();
            } else {
                updateServer.send(500, "text/plain", "Update failed. Check the firmware file and try again.");
            }
        },
        []() {
            if (!otaAuthorized()) return;
            HTTPUpload &upload = updateServer.upload();

            if (upload.status == UPLOAD_FILE_START) {
                otaUploadSucceeded = false;
                otaUploadFailed = false;
                if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
                    otaUploadFailed = true;
                    Update.printError(Serial);
                }
            } else if (upload.status == UPLOAD_FILE_WRITE) {
                if (!otaUploadFailed) {
                    size_t written = Update.write(upload.buf, upload.currentSize);
                    if (written != upload.currentSize) {
                        otaUploadFailed = true;
                        Update.printError(Serial);
                    }
                }
            } else if (upload.status == UPLOAD_FILE_END) {
                if (!otaUploadFailed && Update.end(true)) {
                    otaUploadSucceeded = true;
                } else {
                    otaUploadFailed = true;
                    Update.printError(Serial);
                }
            } else if (upload.status == UPLOAD_FILE_ABORTED) {
                Update.abort();
                otaUploadFailed = true;
            }
        }
    );

    updateServer.onNotFound([]() {
        updateServer.send(404, "text/plain", "Not found");
    });

    updateServer.begin();
    otaServerStarted = true;
}

static void buildHomePage() {
    clearPage();
    appendPlainLine("Welcome to CardWeb " + String(APP_VERSION));
    appendPlainLine("Wi-Fi: connected");
    appendPlainLine("IP: " + WiFi.localIP().toString());
    appendPlainLine("Basic HTML text and links");
    appendPlainLine("");
    appendPlainLine("Fn+1  enter website address");
    appendPlainLine("Fn+2  Wi-Fi settings");
    appendPlainLine("Fn+3  toggle virtual mouse");
    appendPlainLine("Fn+4  center virtual mouse");
    appendPlainLine("Tab   next link");
    appendPlainLine("Space click link under pointer");
    appendPlainLine("");
    appendPlainLine("Firmware updates over Wi-Fi:");
    appendPlainLine("http://" + WiFi.localIP().toString() + "/update");
    appendPlainLine("Login cardweb / PIN at top");
    scrollOffset = 0;
    currentUrl = "";
    statusMessage = "Ready";
}

static void startWiFiConnection(bool saveCredentials) {
    if (saveCredentials) {
        savedSsid = wifiSsidInput;
        savedPassword = wifiPasswordInput;
        preferences.putString("ssid", savedSsid);
        preferences.putString("pass", savedPassword);
    }

    if (wifiSsidInput.length() == 0) {
        statusMessage = "Enter network name";
        screenMode = SCREEN_WIFI_SSID;
        drawCurrentScreen();
        return;
    }

    WiFi.disconnect(true);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(wifiSsidInput.c_str(), wifiPasswordInput.c_str());

    screenMode = SCREEN_CONNECTING;
    wifiStartedAt = millis();
    drawConnecting();
}

static void enterWifiSettings() {
    wifiSsidInput = savedSsid;
    wifiPasswordInput = savedPassword;
    screenMode = SCREEN_WIFI_SSID;
    drawInputScreen();
}

static void openAddressBar() {
    addressInput = currentUrl;
    screenMode = SCREEN_ADDRESS;
    drawInputScreen();
}

static void navigateToLink(int linkId) {
    if (linkId < 0 || linkId >= (int)pageLinks.size()) return;
    loadUrl(pageLinks[linkId].url, true);
}

static void selectNextLink() {
    if (pageLinks.empty()) {
        selectedLink = -1;
        return;
    }

    selectedLink = (selectedLink + 1) % (int)pageLinks.size();
    PageLink &link = pageLinks[selectedLink];

    if (link.line < scrollOffset) scrollOffset = link.line;
    else if (link.line >= scrollOffset + VISIBLE_LINES) {
        scrollOffset = link.line - VISIBLE_LINES + 1;
    }

    mouseX = constrain(5.0f + link.column * 6.0f + 2.0f, 2.0f, 237.0f);
    mouseY = CONTENT_Y + (link.line - scrollOffset) * LINE_HEIGHT + 3;
    drawBrowser();
}

static void handleAddressKeys(const Keyboard_Class::KeysState &keys) {
    for (char c : keys.word) {
        if (addressInput.length() < 180) addressInput += c;
    }
    if ((keys.backspace || keys.del) && addressInput.length() > 0) {
        addressInput.remove(addressInput.length() - 1);
    }
    if (keys.enter) {
        String target = addressInput;
        screenMode = SCREEN_BROWSER;
        if (target.length() > 0) loadUrl(target, true);
        else drawBrowser();
        return;
    }
    if (keys.esc) {
        screenMode = SCREEN_BROWSER;
        drawBrowser();
        return;
    }
    drawInputScreen();
}

static void handleWifiKeys(const Keyboard_Class::KeysState &keys) {
    String &active = (screenMode == SCREEN_WIFI_SSID) ? wifiSsidInput : wifiPasswordInput;

    for (char c : keys.word) {
        if (active.length() < 64) active += c;
    }
    if ((keys.backspace || keys.del) && active.length() > 0) {
        active.remove(active.length() - 1);
    }

    if (keys.tab) {
        screenMode = (screenMode == SCREEN_WIFI_SSID) ? SCREEN_WIFI_PASS : SCREEN_WIFI_SSID;
        drawInputScreen();
        return;
    }

    if (keys.enter) {
        if (screenMode == SCREEN_WIFI_SSID) {
            screenMode = SCREEN_WIFI_PASS;
            drawInputScreen();
        } else {
            startWiFiConnection(true);
        }
        return;
    }

    if (keys.esc) {
        if (WiFi.status() == WL_CONNECTED) {
            screenMode = SCREEN_BROWSER;
            drawBrowser();
        } else {
            drawInputScreen();
        }
        return;
    }

    drawInputScreen();
}

static void handleBrowserKeys(const Keyboard_Class::KeysState &keys) {
    if (keys.f1) {
        openAddressBar();
        return;
    }
    if (keys.f2) {
        enterWifiSettings();
        return;
    }
    if (keys.f3) {
        mouseEnabled = !mouseEnabled;
        if (mouseEnabled) calibrateMouse();
        else drawBrowser();
        return;
    }
    if (keys.f4) {
        calibrateMouse();
        return;
    }
    if (keys.tab) {
        selectNextLink();
        return;
    }
    if (keys.left) {
        navigateBack();
        return;
    }
    if (keys.right) {
        navigateForward();
        return;
    }
    if (keys.up) {
        scrollOffset = max(0, scrollOffset - 3);
        drawBrowser();
        return;
    }
    if (keys.down) {
        scrollOffset = min(max(0, (int)pageLines.size() - VISIBLE_LINES),
                           scrollOffset + 3);
        drawBrowser();
        return;
    }
    if (keys.enter && selectedLink >= 0) {
        navigateToLink(selectedLink);
        return;
    }
    if (keys.space) {
        int hovered = linkUnderMouse();
        if (hovered >= 0) navigateToLink(hovered);
        return;
    }
    if (keys.esc) {
        navigateBack();
        return;
    }
}

static void handleKeyboard() {
    auto &keyboard = M5Cardputer.Keyboard;
    if (!keyboard.isChange() || !keyboard.isPressed()) return;

    Keyboard_Class::KeysState keys = keyboard.keysState();

    if (screenMode == SCREEN_ADDRESS) {
        handleAddressKeys(keys);
    } else if (screenMode == SCREEN_WIFI_SSID || screenMode == SCREEN_WIFI_PASS) {
        handleWifiKeys(keys);
    } else if (screenMode == SCREEN_BROWSER) {
        handleBrowserKeys(keys);
    }
}

void setup() {
    auto cfg = M5.config();
    M5Cardputer.begin(cfg, true);

    M5Cardputer.Display.setRotation(0);
    M5Cardputer.Display.setBrightness(180);

    Serial.begin(115200);
    Serial.println();
    Serial.println(String("CardWeb ") + APP_VERSION + " starting");

    preferences.begin("cardweb", false);
    savedSsid = preferences.getString("ssid", "");
    savedPassword = preferences.getString("pass", "");

    clearPage();

    M5.Imu.update();
    m5::imu_data_t initialImu = M5.Imu.getImuData();
    imuBaseX = initialImu.accel.x;
    imuBaseY = initialImu.accel.y;
    firstImuSample = false;

    if (savedSsid.length() > 0) {
        wifiSsidInput = savedSsid;
        wifiPasswordInput = savedPassword;
        startWiFiConnection(false);
    } else {
        screenMode = SCREEN_WIFI_SSID;
        wifiSsidInput = "";
        wifiPasswordInput = "";
        drawInputScreen();
    }
}

void loop() {
    M5Cardputer.update();

    if (otaServerStarted) updateServer.handleClient();

    if (screenMode == SCREEN_CONNECTING) {
        if (WiFi.status() == WL_CONNECTED) {
            startOtaServer();
            screenMode = SCREEN_BROWSER;
            buildHomePage();
            drawBrowser();
        } else if (millis() - wifiStartedAt > 25000) {
            statusMessage = "Wi-Fi connection timed out";
            screenMode = SCREEN_WIFI_SSID;
            drawInputScreen();
        }
    }

    if (screenMode == SCREEN_BROWSER) updateMouse();
    handleKeyboard();

    delay(5);
}
