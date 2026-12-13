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

static const char *APP_VERSION = "0.3.2";
static const uint8_t NO_LINK = 255;
static const int PAGE_WIDTH_CHARS = 38;
static const int MAX_PAGE_LINES = 400;
static const int MAX_PAGE_LINKS = 96;
static const size_t MAX_DOWNLOAD_BYTES = 1024 * 1024;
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
        text.reserve(PAGE_WIDTH_CHARS);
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
bool otaServerStarted = false;
bool otaUploadSucceeded = false;
bool otaUploadFailed = false;
bool pageTruncated = false;

int pointerCol = 0;
int pointerRow = 0;

unsigned long wifiStartedAt = 0;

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
        lower = lowerCopy(value);
    }

    // Wikipedia's mobile host usually serves a less elaborate article view.
    int schemeEnd = value.indexOf("://");
    int hostStart = schemeEnd >= 0 ? schemeEnd + 3 : 0;
    int hostEnd = value.indexOf('/', hostStart);
    if (hostEnd < 0) hostEnd = value.length();
    String host = lower.substring(hostStart, hostEnd);

    if (host.endsWith(".wikipedia.org") && !host.endsWith(".m.wikipedia.org") && host != "m.wikipedia.org") {
        String language = host.substring(0, host.length() - String(".wikipedia.org").length());
        value = value.substring(0, hostStart) + language + ".m.wikipedia.org" +
                value.substring(hostEnd);
        lower = lowerCopy(value);
        hostEnd = value.indexOf('/', hostStart);
        if (hostEnd < 0) hostEnd = value.length();
        host = lower.substring(hostStart, hostEnd);
    }

    // The old Reddit frontend remains server-rendered, unlike the modern JS app.
    if (host == "reddit.com" || host == "www.reddit.com" || host == "new.reddit.com") {
        value = value.substring(0, hostStart) + "old.reddit.com" +
                value.substring(hostEnd);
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
           name == "hr" || name == "pre" || name == "main" ||
           name == "section" || name == "ul" || name == "ol" ||
           name == "dl" || name == "dt" || name == "dd" ||
           name == "figure" || name == "figcaption" ||
           name == "item" || name == "entry" || name == "channel" ||
           name == "title" || name == "description" ||
           name == "summary" || name == "pubdate" ||
           name == "updated" || name == "author";
}

class StreamHtmlParser {
public:
    explicit StreamHtmlParser(const String &base) : baseUrl(base) {}

    void feedHtml(char c) {
        if (pageTruncated) return;

        if (inTag) {
            if (inComment) {
                if (c == '-') {
                    if (commentDashes < 2) ++commentDashes;
                } else if (c == '>' && commentDashes >= 2) {
                    inComment = false;
                    inTag = false;
                    tagBuffer = "";
                    commentDashes = 0;
                } else {
                    commentDashes = 0;
                }
                return;
            }

            if (tagBuffer.length() < 260) tagBuffer += c;
            else tagOverflow = true;

            if (!inComment && tagBuffer == "!--") {
                inComment = true;
                commentDashes = 0;
                return;
            }

            if (quoteChar != 0) {
                if (c == quoteChar) quoteChar = 0;
                return;
            }

            if (c == '"' || c == '\'') {
                quoteChar = c;
                return;
            }

            if (c == '>') {
                if (!tagOverflow) processTag(tagBuffer);
                tagBuffer = "";
                inTag = false;
                quoteChar = 0;
                tagOverflow = false;
            }
            return;
        }

        if (inEntity) {
            if (c == ';') {
                emitCodePoint(decodeEntity(entityBuffer));
                entityBuffer = "";
                inEntity = false;
                return;
            }
            if (isEntityChar(c) && entityBuffer.length() < 16) {
                entityBuffer += c;
                return;
            }

            emitCodePoint('&');
            for (size_t i = 0; i < entityBuffer.length(); ++i) {
                emitCodePoint((uint8_t)entityBuffer[i]);
            }
            entityBuffer = "";
            inEntity = false;
            feedHtml(c);
            return;
        }

        if (skipElement.length() > 0) {
            if (c == '<') {
                inTag = true;
                tagBuffer = "";
            }
            return;
        }

        if (c == '<') {
            inTag = true;
            tagBuffer = "";
            tagOverflow = false;
            quoteChar = 0;
            return;
        }

        if (c == '&') {
            inEntity = true;
            entityBuffer = "";
            return;
        }

        feedTextByte(c);
    }

    void feedPlain(char c) {
        if (pageTruncated) return;
        feedTextByte(c);
    }

    void finish() {
        if (inEntity) {
            emitCodePoint('&');
            for (size_t i = 0; i < entityBuffer.length(); ++i) {
                emitCodePoint((uint8_t)entityBuffer[i]);
            }
            inEntity = false;
            entityBuffer = "";
        }
        if (utf8Need > 0) {
            emitCodePoint('?');
            utf8Need = 0;
            utf8CodePoint = 0;
        }
    }

private:
    String baseUrl;
    String tagBuffer;
    String entityBuffer;
    String skipElement;
    bool inTag = false;
    bool inComment = false;
    bool inEntity = false;
    bool tagOverflow = false;
    bool skipHead = false;
    bool lastWasSpace = false;
    char quoteChar = 0;
    int commentDashes = 0;
    int activeLink = -1;
    uint32_t utf8CodePoint = 0;
    int utf8Need = 0;

    static bool isEntityChar(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '#' || c == 'x' || c == 'X';
    }

    static uint32_t decodeEntity(const String &entity) {
        String e = entity;
        e.toLowerCase();
        if (e == "amp") return '&';
        if (e == "lt") return '<';
        if (e == "gt") return '>';
        if (e == "quot") return '"';
        if (e == "apos" || e == "#39") return '\'';
        if (e == "nbsp" || e == "ensp" || e == "emsp") return ' ';
        if (e == "copy") return '*';
        if (e == "reg") return 'R';
        if (e == "ndash" || e == "mdash") return '-';
        if (e == "hellip") return '.';
        if (e == "laquo" || e == "raquo") return '"';

        if (e.startsWith("#")) {
            if (e.length() > 2 && e[1] == 'x') {
                return (uint32_t)strtoul(e.substring(2).c_str(), nullptr, 16);
            }
            return (uint32_t)strtoul(e.substring(1).c_str(), nullptr, 10);
        }
        return '?';
    }

    void emitCodePoint(uint32_t cp) {
        if (cp == '\r') return;
        if (cp == '\n') {
            appendPageNewline();
            lastWasSpace = true;
            return;
        }
        if (cp == '\t' || cp == ' ' || cp == 0x00A0) {
            if (!lastWasSpace && !pageLines.empty() &&
                pageLines.back().text.length() > 0) {
                appendPageChar(' ', activeLink);
            }
            lastWasSpace = true;
            return;
        }
        if (cp < 32) return;

        if (cp <= 126) {
            appendPageChar((char)cp, activeLink);
            lastWasSpace = false;
            return;
        }

        // Transliterate Cyrillic to readable ASCII because the default
        // Cardputer bitmap font does not cover the full Unicode range.
        static const char *upperRu[32] = {
            "A","B","V","G","D","E","Zh","Z","I","Y","K","L","M","N","O",
            "P","R","S","T","U","F","Kh","Ts","Ch","Sh","Shch","'","Y","'","E","Yu","Ya"
        };
        static const char *lowerRu[32] = {
            "a","b","v","g","d","e","zh","z","i","y","k","l","m","n","o",
            "p","r","s","t","u","f","kh","ts","ch","sh","shch","'","y","'","e","yu","ya"
        };

        if (cp == 0x0401) appendPageText("Yo", activeLink);
        else if (cp == 0x0451) appendPageText("yo", activeLink);
        else if (cp >= 0x0410 && cp <= 0x042F) {
            appendPageText(upperRu[cp - 0x0410], activeLink);
        } else if (cp >= 0x0430 && cp <= 0x044F) {
            appendPageText(lowerRu[cp - 0x0430], activeLink);
        } else {
            appendPageChar('?', activeLink);
        }
        lastWasSpace = false;
    }

    void feedTextByte(char value) {
        uint8_t c = (uint8_t)value;

        if (utf8Need == 0) {
            if (c < 0x80) {
                emitCodePoint(c);
            } else if ((c & 0xE0) == 0xC0) {
                utf8CodePoint = c & 0x1F;
                utf8Need = 1;
            } else if ((c & 0xF0) == 0xE0) {
                utf8CodePoint = c & 0x0F;
                utf8Need = 2;
            } else if ((c & 0xF8) == 0xF0) {
                utf8CodePoint = c & 0x07;
                utf8Need = 3;
            } else {
                emitCodePoint('?');
            }
            return;
        }

        if ((c & 0xC0) != 0x80) {
            utf8Need = 0;
            utf8CodePoint = 0;
            emitCodePoint('?');
            feedTextByte(value);
            return;
        }

        utf8CodePoint = (utf8CodePoint << 6) | (c & 0x3F);
        --utf8Need;
        if (utf8Need == 0) {
            emitCodePoint(utf8CodePoint);
            utf8CodePoint = 0;
        }
    }

    void processTag(String tag) {
        tag.trim();
        if (tag.length() == 0) return;

        String lower = tag;
        lower.toLowerCase();
        bool closing = lower.startsWith("/");
        if (closing) {
            tag.remove(0, 1);
            lower.remove(0, 1);
        }

        int nameEnd = 0;
        while (nameEnd < (int)lower.length() &&
               lower[nameEnd] != ' ' && lower[nameEnd] != '/' &&
               lower[nameEnd] != '\t' && lower[nameEnd] != '\r' &&
               lower[nameEnd] != '\n') {
            ++nameEnd;
        }
        if (nameEnd == 0) return;

        String name = lower.substring(0, nameEnd);

        if (skipElement.length() > 0) {
            if (closing && name == skipElement) skipElement = "";
            return;
        }

        if (name == "head") {
            skipHead = !closing;
            return;
        }
        if (skipHead) return;

        if (name == "script" || name == "style" || name == "noscript" ||
            name == "svg" || name == "iframe" || name == "template" ||
            name == "canvas" || name == "nav" || name == "header" ||
            name == "footer" || name == "aside" || name == "form") {
            if (!closing) skipElement = name;
            return;
        }

        if (name == "link" && !closing && (int)pageLinks.size() < MAX_PAGE_LINKS) {
            String atomHref = extractAttribute(tag, "href");
            atomHref = resolveHref(baseUrl, atomHref);
            if (atomHref.length() > 0) {
                PageLink link;
                link.url = atomHref;
                link.line = pageLines.empty() ? 0 : (int)pageLines.size() - 1;
                link.column = pageLines.empty() ? 0 : pageLines.back().text.length();
                pageLinks.push_back(link);
                activeLink = (int)pageLinks.size() - 1;
            }
        }

        if (name == "a") {
            if (closing) {
                activeLink = -1;
            } else if ((int)pageLinks.size() < MAX_PAGE_LINKS) {
                String href = extractAttribute(tag, "href");
                if (href.length() > 220) href = href.substring(0, 220);
                href = resolveHref(baseUrl, href);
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
            if (alt.length() > 0) {
                appendPageText("[" + alt + "]", activeLink);
            } else {
                appendPageText("[image]", activeLink);
            }
        }

        if (isBlockTag(name)) {
            if (name == "li" && !closing) {
                appendPageNewline();
                appendPageText("* ", activeLink);
            } else {
                appendPageNewline();
                if (!closing) {
                    if (name == "h1") appendPageText("# ", activeLink);
                    else if (name == "h2") appendPageText("## ", activeLink);
                    else if (name == "h3") appendPageText("> ", activeLink);
                }
            }
            lastWasSpace = true;
        }

        if (!closing && name == "hr") {
            appendPageText("----------------", activeLink);
            appendPageNewline();
        }
    }
};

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
    appendPlainLine("Downloading page...");
    drawBrowser();

    HTTPClient http;
    WiFiClient plainClient;
    WiFiClientSecure secureClient;

    http.setConnectTimeout(12000);
    http.setTimeout(9000);
    http.setReuse(false);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setRedirectLimit(6);

    const char *headerKeys[] = {"Content-Type"};
    http.collectHeaders(headerKeys, 1);
    http.setUserAgent("Mozilla/5.0 (Linux; Android 10; Mobile) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Mobile Safari/537.36 CardWeb/0.3");
    
    bool started = false;
    if (lowerCopy(url).startsWith("https://")) {
        // TLS encryption is enabled, but server certificates are not validated
        // yet. Do not enter passwords or other sensitive information.
        secureClient.setInsecure();
        started = http.begin(secureClient, url);
    } else {
        started = http.begin(plainClient, url);
    }

    if (!started) {
        http.end();
        showErrorPage("Could not start HTTP client.");
        drawBrowser();
        return false;
    }

    http.addHeader("Accept", "text/html,application/xhtml+xml,application/xml,text/plain;q=0.9,*/*;q=0.5");
    http.addHeader("Accept-Encoding", "identity");
    http.addHeader("Connection", "close");

    int code = http.GET();
    if (code < 200 || code >= 400) {
        http.end();
        String why = "HTTP status: " + String(code);
        if (code == 403 || code == 429 || code == 503) {
            why += " (site may require scripts, cookies, or anti-bot check)";
        }
        showErrorPage(why);
        drawBrowser();
        return false;
    }

    // Do not trust Content-Type to decide how the body is parsed.
    // Some servers return HTML as text/plain or octet-stream, and some
    // return an incorrect HTML content type for non-HTML payloads.
    // Always inspect the actual response prefix before choosing the parser.
    String contentType = lowerCopy(http.header("Content-Type"));
    (void)contentType;

    StreamHtmlParser parser(url);
    WiFiClient *stream = http.getStreamPtr();
    int contentLength = http.getSize();
    size_t downloaded = 0;
    unsigned long startedAt = millis();
    unsigned long lastDataAt = startedAt;
    bool transferCutoff = false;

    // Some lightweight endpoints incorrectly label HTML as text/plain or
    // application/octet-stream. Inspect a short prefix before choosing mode.
    // The prefix is tiny and is immediately passed to the streaming parser.
    char sniff[96];
    size_t sniffLength = 0;
    bool modeDecided = false;
    bool decidedHtml = false;

    while (downloaded < MAX_DOWNLOAD_BYTES &&
           millis() - startedAt < 50000UL) {
        while (stream->available()) {
            int value = stream->read();
            if (value < 0) break;

            ++downloaded;
            lastDataAt = millis();
            char ch = (char)value;

            if (!modeDecided) {
                if (sniffLength < sizeof(sniff)) sniff[sniffLength++] = ch;

                // Ignore leading whitespace and an optional UTF-8 BOM.
                // In particular, do not classify a document as plain text
                // just because it starts with one or more blank lines.
                size_t p = 0;
                bool partialBom = sniffLength > 0 &&
                                  (uint8_t)sniff[0] == 0xEF &&
                                  sniffLength < 3;
                if (!partialBom) {
                    if (sniffLength >= 3 &&
                        (uint8_t)sniff[0] == 0xEF &&
                        (uint8_t)sniff[1] == 0xBB &&
                        (uint8_t)sniff[2] == 0xBF) {
                        p = 3;
                    }
                    while (p < sniffLength &&
                           (sniff[p] == ' ' || sniff[p] == '\t' ||
                            sniff[p] == '\r' || sniff[p] == '\n')) ++p;
                }

                bool haveSignificantByte = !partialBom && p < sniffLength;
                if (haveSignificantByte || sniffLength >= sizeof(sniff)) {
                    decidedHtml = haveSignificantByte && sniff[p] == '<';
                    modeDecided = true;

                    for (size_t n = 0; n < sniffLength; ++n) {
                        if (decidedHtml) parser.feedHtml(sniff[n]);
                        else parser.feedPlain(sniff[n]);
                    }
                    sniffLength = 0;
                }
            } else {
                if (decidedHtml) parser.feedHtml(ch);
                else parser.feedPlain(ch);
            }

            if (downloaded >= MAX_DOWNLOAD_BYTES) {
                transferCutoff = true;
                break;
            }
        }

        if (contentLength >= 0 && downloaded >= (size_t)contentLength) break;
        if (!http.connected() && !stream->available()) break;
        if (millis() - lastDataAt > 3000UL) break;

        M5Cardputer.update();
        delay(1);
    }

    // If the server sent only a short response, flush the sniff buffer now.
    if (!modeDecided) {
        size_t p = 0;
        while (p < sniffLength && (sniff[p] == ' ' || sniff[p] == '\\t' ||
               sniff[p] == '\\r' || sniff[p] == '\\n')) ++p;
        decidedHtml = p < sniffLength && sniff[p] == '<';
        for (size_t n = 0; n < sniffLength; ++n) {
            if (decidedHtml) parser.feedHtml(sniff[n]);
            else parser.feedPlain(sniff[n]);
        }
    }

    if (contentLength > 0 && downloaded < (size_t)contentLength) {
        transferCutoff = true;
    }

    parser.finish();
    http.end();

    if (pageLines.empty() ||
        (pageLines.size() == 1 && pageLines[0].text.length() == 0)) {
        showErrorPage("The page contained no readable text.");
        drawBrowser();
        return false;
    }

    if (transferCutoff || pageTruncated) {
        if (pageLines.size() >= (size_t)MAX_PAGE_LINES) {
            pageLines.pop_back();
        }
        pageTruncated = false;
        appendPageNewline();
        appendPlainLine("[Page shortened: device limit]");
    }

    currentUrl = url;
    if (remember) addHistory(url);
    statusMessage = "Loaded";
    scrollOffset = 0;
    pointerCol = 0;
    pointerRow = 0;
    selectedLink = -1;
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

static int linkUnderPointer() {
    int lineIndex = scrollOffset + pointerRow;
    if (lineIndex < 0 || lineIndex >= (int)pageLines.size() ||
        pointerCol < 0 || pointerCol >= PAGE_WIDTH_CHARS) return -1;

    uint8_t id = pageLines[lineIndex].linkAt[pointerCol];
    return id == NO_LINK ? -1 : (int)id;
}

static void drawContentRow(int row) {
    if (row < 0 || row >= VISIBLE_LINES) return;

    int y = CONTENT_Y + row * LINE_HEIGHT;
    M5Cardputer.Display.fillRect(0, y - 1, M5Cardputer.Display.width(),
                                 LINE_HEIGHT, TFT_BLACK);
    drawPageLine(scrollOffset + row, y);

    if (row == pointerRow) {
        int x = 5 + pointerCol * 6;
        M5Cardputer.Display.drawRect(x - 1, y - 1, 8, 10, TFT_YELLOW);
    }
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
        drawContentRow(row);
    }

    display.drawFastHLine(4, h - 17, w - 8, 0x4208);
    display.setTextColor(TFT_CYAN, TFT_BLACK);
    display.drawString("; , . / MOVE  ENTER OPEN  TAB LINK", 5, h - 12);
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
    appendPlainLine("");
    appendPlainLine("Fn+1  enter website address");
    appendPlainLine("Fn+2  Wi-Fi settings");
    appendPlainLine("; , . / move cursor without Fn");
    appendPlainLine("Enter opens link at cursor");
    appendPlainLine("Tab selects next link");
    appendPlainLine("Fn+5 / Fn+6 back / forward");
    appendPlainLine("");
    appendPlainLine("Try Wikipedia:");
    appendPlainLine("en.m.wikipedia.org");
    appendPlainLine("ru.m.wikipedia.org");
    appendPlainLine("");
    appendPlainLine("Try Reddit:");
    appendPlainLine("old.reddit.com/r/...");
    appendPlainLine("or subreddit .rss feeds");
    appendPlainLine("");
    appendPlainLine("OTA update address:");
    appendPlainLine("http://" + WiFi.localIP().toString() + "/update");
    appendPlainLine("Login cardweb / PIN at top");
    scrollOffset = 0;
    pointerCol = 0;
    pointerRow = 0;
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

    pointerCol = constrain(link.column, 0, PAGE_WIDTH_CHARS - 1);
    pointerRow = constrain(link.line - scrollOffset, 0, VISIBLE_LINES - 1);
    drawBrowser();
}

static void movePointer(int dx, int dy) {
    int oldRow = pointerRow;
    int oldScroll = scrollOffset;

    pointerCol = constrain(pointerCol + dx, 0, PAGE_WIDTH_CHARS - 1);

    if (dy < 0) {
        if (pointerRow > 0) --pointerRow;
        else if (scrollOffset > 0) --scrollOffset;
    } else if (dy > 0) {
        if (pointerRow < VISIBLE_LINES - 1) {
            ++pointerRow;
        } else if (scrollOffset + VISIBLE_LINES < (int)pageLines.size()) {
            ++scrollOffset;
        }
    }

    selectedLink = linkUnderPointer();

    if (oldScroll != scrollOffset) {
        drawBrowser();
    } else {
        drawContentRow(oldRow);
        if (pointerRow != oldRow) drawContentRow(pointerRow);
    }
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
    if (keys.f5) {
        navigateBack();
        return;
    }
    if (keys.f6) {
        navigateForward();
        return;
    }
    if (keys.tab) {
        selectNextLink();
        return;
    }

    // On the Cardputer, Fn + ; , . / are the four arrow keys.
    // Redraw only the affected text row(s), not the complete LCD.
    // Use the physical ; , . / keys as arrows without holding Fn.
    // The same directions also work through the keyboard driver's Fn layer.
    bool moved = false;
    for (char key : keys.word) {
        if (key == ';') {
            movePointer(0, -1); moved = true;
        } else if (key == ',') {
            movePointer(-1, 0); moved = true;
        } else if (key == '.') {
            movePointer(0, 1); moved = true;
        } else if (key == '/') {
            movePointer(1, 0); moved = true;
        }
    }
    if (moved) return;

    if (keys.left) {
        movePointer(-1, 0);
        return;
    }
    if (keys.right) {
        movePointer(1, 0);
        return;
    }
    if (keys.up) {
        movePointer(0, -1);
        return;
    }
    if (keys.down) {
        movePointer(0, 1);
        return;
    }

    if (keys.enter || keys.space) {
        int target = linkUnderPointer();
        if (target < 0) target = selectedLink;
        if (target >= 0) navigateToLink(target);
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

    handleKeyboard();

    delay(5);
}
