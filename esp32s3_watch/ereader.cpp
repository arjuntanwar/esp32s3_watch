#include "ereader.h"
#include "utils.h"
#include "icons.h"
#include "menu.h"
#include "pins.h"
#include "config.h"
#include <U8g2lib.h>
#include <SPIFFS.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WebServer.h>

extern U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2;

// =================================================
// E-READER CONSTANTS
// =================================================
#define MAX_CHAPTERS 10
#define MAX_TOPICS 20
#define MAX_LINES 500
#define LINES_PER_SCREEN 5
#define VISIBLE_ITEMS 5

// =================================================
// E-READER STATE
// =================================================
enum ReaderScreen { READER_MAIN, READER_CHAPTERS, READER_TOPICS, READER_READ };
ReaderScreen readerScreen = READER_MAIN;
int readerCursor = 0;
int readerScrollTop = 0;
int selectedChapter = 0;
int selectedTopic = 0;
int scrollPosition = 0;

String chapters[MAX_CHAPTERS];
int chapterCount = 0;
String topics[MAX_TOPICS];
int topicCount = 0;
String currentChapter = "";
String textLines[MAX_LINES];
int lineCount = 0;

bool ereaderActive = false;

// =================================================
// WEB SERVER STATE
// =================================================
static WebServer readerServer(80);
static bool webActive = false;
static const char* READER_AP_SSID = "ESP32-Reader";
static const char* READER_AP_PASS = "12345678";

// RTC Memory for resume
RTC_DATA_ATTR int rtc_lastChapter = 0;
RTC_DATA_ATTR int rtc_lastTopic = 0;
RTC_DATA_ATTR int rtc_lastScrollPos = 0;
RTC_DATA_ATTR bool rtc_hasResumeData = false;

// =================================================
// FORWARD DECLARATIONS
// =================================================
void loadChapters();
void saveChapters();
void loadTopics(int ch);
void saveTopics(int ch);
void loadContent(int ch, int topic);
void addChapter(String name);
void displayReaderMenu();
void displayChapters();
void displayTopics();
void displayContent();
void handleReaderButtons();
void startReaderWeb();
void stopReaderWeb();
void handleReaderWeb();
String buildWebPage();

// =================================================
// FILE MANAGEMENT
// =================================================
void loadChapters() {
    File file = SPIFFS.open("/chapters.json", FILE_READ);
    if (!file) return;

    DynamicJsonDocument doc(2048);
    deserializeJson(doc, file);
    JsonArray arr = doc.as<JsonArray>();
    chapterCount = 0;
    for (JsonVariant v : arr) {
        if (chapterCount < MAX_CHAPTERS) chapters[chapterCount++] = v.as<String>();
    }
    file.close();
}

void saveChapters() {
    DynamicJsonDocument doc(2048);
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < chapterCount; i++) arr.add(chapters[i]);

    File file = SPIFFS.open("/chapters.json", FILE_WRITE);
    serializeJson(doc, file);
    file.close();
}

void loadTopics(int ch) {
    String path = "/ch" + String(ch + 1) + ".json";
    File file = SPIFFS.open(path, FILE_READ);
    topicCount = 0;
    if (!file) return;

    DynamicJsonDocument doc(2048);
    deserializeJson(doc, file);
    JsonArray arr = doc.as<JsonArray>();
    for (JsonVariant v : arr) {
        if (topicCount < MAX_TOPICS) topics[topicCount++] = v.as<String>();
    }
    file.close();
}

void saveTopics(int ch) {
    String path = "/ch" + String(ch + 1) + ".json";
    DynamicJsonDocument doc(2048);
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < topicCount; i++) arr.add(topics[i]);

    File file = SPIFFS.open(path, FILE_WRITE);
    serializeJson(doc, file);
    file.close();
}

void loadContent(int ch, int topic) {
    String path = "/ch" + String(ch + 1) + "_" + String(topic + 1) + ".txt";
    File file = SPIFFS.open(path, FILE_READ);
    lineCount = 0;

    if (!file) {
        textLines[lineCount++] = "No content";
        return;
    }

    while (file.available() && lineCount < MAX_LINES) {
        String line = file.readStringUntil('\n');
        line.trim();
        while (line.length() > 21 && lineCount < MAX_LINES) {
            int wrap = 21;
            for (int i = 21; i > 15; i--) {
                if (i < line.length() && line.charAt(i) == ' ') {
                    wrap = i;
                    break;
                }
            }
            textLines[lineCount++] = line.substring(0, wrap);
            line = line.substring(wrap);
            line.trim();
        }
        if (line.length() > 0 && lineCount < MAX_LINES) {
            textLines[lineCount++] = line;
        }
    }
    file.close();
}

void addChapter(String name) {
    if (chapterCount >= MAX_CHAPTERS) return;
    chapters[chapterCount++] = name;
    saveChapters();

    topicCount = 0;
    topics[topicCount++] = "Topic 1";
    topics[topicCount++] = "Topic 2";
    topics[topicCount++] = "Topic 3";
    saveTopics(chapterCount - 1);

    for (int i = 0; i < topicCount; i++) {
        String path = "/ch" + String(chapterCount) + "_" + String(i + 1) + ".txt";
        File f = SPIFFS.open(path, FILE_WRITE);
        if (f) {
            f.print("Content for " + name + " - " + topics[i] + "\n\nEdit this via web editor.");
            f.close();
        }
    }
}

// =================================================
// DISPLAY FUNCTIONS
// =================================================
void displayReaderMenu() {
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tf);

    u8g2.drawXBMP(2, 1, 10, 10, icon_folder);
    u8g2.drawStr(15, 9, "E-Reader");
    u8g2.drawLine(0, 12, 128, 12);

    const char* items[] = {"Start Reading", "Web Editor", "Back"};
    for (int i = 0; i < 3; i++) {
        int y = 22 + i * 11;
        if (i == readerCursor) {
            u8g2.setDrawColor(0);
            u8g2.drawBox(0, y - 9, 128, 11);
            u8g2.setDrawColor(1);
            u8g2.drawStr(2, y, "> ");
            u8g2.drawStr(14, y, items[i]);
        } else {
            u8g2.drawStr(2, y, "  ");
            u8g2.drawStr(14, y, items[i]);
        }
    }
    u8g2.sendBuffer();
}

void displayChapters() {
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tf);

    u8g2.drawXBMP(2, 1, 10, 10, icon_folder);
    u8g2.drawStr(15, 9, "Chapters");
    u8g2.drawLine(0, 12, 128, 12);

    if (selectedChapter < readerScrollTop) readerScrollTop = selectedChapter;
    if (selectedChapter >= readerScrollTop + VISIBLE_ITEMS)
        readerScrollTop = selectedChapter - VISIBLE_ITEMS + 1;

    for (int i = 0; i < VISIBLE_ITEMS; i++) {
        int idx = readerScrollTop + i;
        if (idx >= chapterCount) break;
        int y = 24 + i * 9;
        String txt = chapters[idx];
        if (txt.length() > 16) txt = txt.substring(0, 13) + "...";

        if (idx == selectedChapter) {
            u8g2.setDrawColor(0);
            u8g2.drawBox(0, y - 8, 128, 9);
            u8g2.setDrawColor(1);
            u8g2.drawStr(2, y, "> ");
            u8g2.drawStr(14, y, txt.c_str());
        } else {
            u8g2.drawStr(2, y, "  ");
            u8g2.drawStr(14, y, txt.c_str());
        }
    }

    char trackerStr[10];
    sprintf(trackerStr, "%d/%d", selectedChapter + 1, chapterCount);
    u8g2.setCursor(0, 63);
    u8g2.print(trackerStr);
    u8g2.sendBuffer();
}

void displayTopics() {
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tf);

    u8g2.drawXBMP(2, 1, 10, 10, icon_folder);
    String title = currentChapter;
    if (title.length() > 12) title = title.substring(0, 10) + "..";
    u8g2.drawStr(15, 9, title.c_str());
    u8g2.drawLine(0, 12, 128, 12);

    if (selectedTopic < readerScrollTop) readerScrollTop = selectedTopic;
    if (selectedTopic >= readerScrollTop + VISIBLE_ITEMS)
        readerScrollTop = selectedTopic - VISIBLE_ITEMS + 1;

    for (int i = 0; i < VISIBLE_ITEMS; i++) {
        int idx = readerScrollTop + i;
        if (idx >= topicCount) break;
        int y = 24 + i * 9;
        String txt = topics[idx];
        if (txt.length() > 16) txt = txt.substring(0, 13) + "...";

        if (idx == selectedTopic) {
            u8g2.setDrawColor(0);
            u8g2.drawBox(0, y - 8, 128, 9);
            u8g2.setDrawColor(1);
            u8g2.drawStr(2, y, "> ");
            u8g2.drawStr(14, y, txt.c_str());
        } else {
            u8g2.drawStr(2, y, "  ");
            u8g2.drawStr(14, y, txt.c_str());
        }
    }

    char trackerStr[10];
    sprintf(trackerStr, "%d/%d", selectedTopic + 1, topicCount);
    u8g2.setCursor(0, 63);
    u8g2.print(trackerStr);
    u8g2.sendBuffer();
}

void displayContent() {
    int startLine = scrollPosition;
    if (startLine < 0) startLine = 0;
    if (startLine >= lineCount) startLine = lineCount - LINES_PER_SCREEN;
    if (startLine < 0) startLine = 0;

    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tf);

    u8g2.drawXBMP(2, 1, 10, 10, icon_folder);
    u8g2.drawStr(15, 9, "Reading");
    u8g2.drawLine(0, 12, 128, 12);

    for (int i = 0; i < LINES_PER_SCREEN; i++) {
        int idx = startLine + i;
        if (idx >= lineCount) break;
        String line = textLines[idx];
        if (line.length() > 21) line = line.substring(0, 18) + "..";
        u8g2.drawStr(0, 22 + i * 10, line.c_str());
    }

    char trackerStr[10];
    sprintf(trackerStr, "%d/%d", startLine + 1, lineCount);
    u8g2.setCursor(0, 63);
    u8g2.print(trackerStr);
    u8g2.sendBuffer();
}

// =================================================
// WEB SERVER
// =================================================
String buildWebPage() {
    String page = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>E-Reader Editor</title>
<style>
*{margin:0;padding:0;box-sizing:border-box}
body{font-family:-apple-system,Segoe UI,Roboto,sans-serif;background:#0b141a;color:#e9edef;padding:16px}
.container{max-width:720px;margin:0 auto}
h1{color:#00d4aa;font-size:22px;margin-bottom:4px}
.subtitle{color:#888;font-size:13px;margin-bottom:20px}
.card{background:#1a1f24;border-radius:10px;padding:16px;margin-bottom:14px;border:1px solid #2a3339}
.card h2{color:#00d4aa;font-size:15px;margin-bottom:10px;display:flex;justify-content:space-between;align-items:center}
.btn{background:#00d4aa;color:#000;border:none;padding:8px 14px;border-radius:6px;font-weight:600;cursor:pointer;font-size:13px}
.btn:hover{background:#00f0c0}
.btn-danger{background:#c0392b;color:#fff}
.btn-danger:hover{background:#e74c3c}
.btn-sm{padding:4px 10px;font-size:12px}
.chapter-row{display:flex;justify-content:space-between;align-items:center;padding:8px 0;border-bottom:1px solid #2a3339}
.chapter-row:last-child{border-bottom:none}
.chapter-row a{color:#e9edef;text-decoration:none;flex:1;font-size:14px}
.chapter-row a:hover{color:#00d4aa}
input,textarea{width:100%;padding:10px;background:#0d1216;border:1px solid #2a3339;border-radius:6px;color:#e9edef;font-size:14px;font-family:inherit;margin-bottom:8px}
input:focus,textarea:focus{outline:none;border-color:#00d4aa}
textarea{resize:vertical;min-height:200px;font-family:monospace;font-size:13px;line-height:1.5}
.row{display:flex;gap:8px}
.row input{flex:1}
.status{padding:8px 12px;border-radius:6px;margin-bottom:10px;font-size:13px;display:none}
.status.ok{background:#1a3d2e;color:#00d4aa;display:block}
.status.err{background:#3d1a1a;color:#ff6b6b;display:block}
.breadcrumb{color:#888;font-size:12px;margin-bottom:10px}
.breadcrumb a{color:#00d4aa;text-decoration:none}
.hint{color:#666;font-size:11px;margin-top:6px}
</style>
</head>
<body>
<div class="container">
<h1>📖 E-Reader Editor</h1>
<div class="subtitle">Manage chapters, topics, and content</div>
<div class="status" id="status"></div>
<div id="content">Loading...</div>
</div>

<script>
var currentChapter = -1;
var currentTopic = -1;

function showStatus(msg, isErr) {
    var el = document.getElementById('status');
    el.textContent = msg;
    el.className = 'status ' + (isErr ? 'err' : 'ok');
    setTimeout(function() { el.className = 'status'; }, 3000);
}

function api(url, opts) {
    return fetch(url, opts).then(function(r) { return r.text(); });
}

// ---------- CHAPTERS LIST ----------
function loadChapters() {
    currentChapter = -1;
    currentTopic = -1;
    api('/api/chapters').then(function(txt) {
        var chapters = JSON.parse(txt);
        var html = '<div class="card">';
        html += '<h2>Chapters (' + chapters.length + ')<button class="btn btn-sm" onclick="addChapter()">+ Add</button></h2>';
        if (chapters.length === 0) {
            html += '<p style="color:#666;font-size:13px">No chapters yet. Click Add to create one.</p>';
        } else {
            chapters.forEach(function(ch, i) {
                html += '<div class="chapter-row">';
                html += '<a href="#" onclick="openChapter(' + i + ');return false">📕 ' + escapeHtml(ch) + '</a>';
                html += '<button class="btn btn-danger btn-sm" onclick="deleteChapter(' + i + ')">🗑</button>';
                html += '</div>';
            });
        }
        html += '</div>';
        document.getElementById('content').innerHTML = html;
    });
}

// ---------- TOPICS IN CHAPTER ----------
function openChapter(chIdx) {
    currentChapter = chIdx;
    api('/api/topics?ch=' + chIdx).then(function(txt) {
        var topics = JSON.parse(txt);
        var html = '<div class="breadcrumb"><a href="#" onclick="loadChapters();return false">Chapters</a> › ' + escapeHtml(chapters_name_cache[chIdx] || '') + '</div>';
        html += '<div class="card">';
        html += '<h2>Topics (' + topics.length + ')<button class="btn btn-sm" onclick="addTopic()">+ Add</button></h2>';
        if (topics.length === 0) {
            html += '<p style="color:#666;font-size:13px">No topics yet.</p>';
        } else {
            topics.forEach(function(t, i) {
                html += '<div class="chapter-row">';
                html += '<a href="#" onclick="openTopic(' + i + ');return false">📄 ' + escapeHtml(t) + '</a>';
                html += '<button class="btn btn-danger btn-sm" onclick="deleteTopic(' + i + ')">🗑</button>';
                html += '</div>';
            });
        }
        html += '</div>';
        document.getElementById('content').innerHTML = html;
    });
}

// ---------- TOPIC CONTENT EDITOR ----------
function openTopic(tIdx) {
    currentTopic = tIdx;
    Promise.all([
        api('/api/content?ch=' + currentChapter + '&topic=' + tIdx),
        api('/api/topic_name?ch=' + currentChapter + '&topic=' + tIdx)
    ]).then(function(vals) {
        var content = vals[0];
        var name = vals[1];
        var html = '<div class="breadcrumb"><a href="#" onclick="loadChapters();return false">Chapters</a> › ';
        html += '<a href="#" onclick="openChapter(' + currentChapter + ');return false">Topics</a> › ' + escapeHtml(name) + '</div>';
        html += '<div class="card">';
        html += '<h2>Edit: ' + escapeHtml(name) + '</h2>';
        html += '<input id="topicName" value="' + escapeHtml(name) + '" placeholder="Topic name">';
        html += '<textarea id="topicContent" placeholder="Write content here...">' + escapeHtml(content) + '</textarea>';
        html += '<div class="row" style="margin-top:8px">';
        html += '<button class="btn" onclick="saveTopic()">💾 Save</button>';
        html += '<button class="btn btn-danger" onclick="openChapter(' + currentChapter + ')">Cancel</button>';
        html += '</div>';
        html += '<div class="hint">Tip: Each line will be wrapped on the OLED. Keep lines short for best display.</div>';
        html += '</div>';
        document.getElementById('content').innerHTML = html;
    });
}

// ---------- ACTIONS ----------
function addChapter() {
    var name = prompt('Chapter name:');
    if (!name) return;
    api('/api/add_chapter', {method:'POST', body:name}).then(function() {
        showStatus('Chapter added');
        loadChapters();
    });
}

function deleteChapter(idx) {
    if (!confirm('Delete this chapter and all its topics?')) return;
    api('/api/delete_chapter?ch=' + idx, {method:'POST'}).then(function() {
        showStatus('Chapter deleted');
        loadChapters();
    });
}

function addTopic() {
    var name = prompt('Topic name:');
    if (!name) return;
    api('/api/add_topic?ch=' + currentChapter, {method:'POST', body:name}).then(function() {
        showStatus('Topic added');
        openChapter(currentChapter);
    });
}

function deleteTopic(idx) {
    if (!confirm('Delete this topic?')) return;
    api('/api/delete_topic?ch=' + currentChapter + '&topic=' + idx, {method:'POST'}).then(function() {
        showStatus('Topic deleted');
        openChapter(currentChapter);
    });
}

function saveTopic() {
    var name = document.getElementById('topicName').value;
    var content = document.getElementById('topicContent').value;
    var params = 'ch=' + currentChapter + '&topic=' + currentTopic;
    Promise.all([
        api('/api/rename_topic?' + params, {method:'POST', body:name}),
        api('/api/save_content?' + params, {method:'POST', body:content})
    ]).then(function() {
        showStatus('Saved!');
    });
}

function escapeHtml(t) {
    var d = document.createElement('div');
    d.textContent = t;
    return d.innerHTML;
}

// Cache chapter names for breadcrumb
var chapters_name_cache = [];
var _origLoadChapters = loadChapters;
loadChapters = function() {
    currentChapter = -1;
    currentTopic = -1;
    api('/api/chapters').then(function(txt) {
        var chapters = JSON.parse(txt);
        chapters_name_cache = chapters;
        var html = '<div class="card">';
        html += '<h2>Chapters (' + chapters.length + ')<button class="btn btn-sm" onclick="addChapter()">+ Add</button></h2>';
        if (chapters.length === 0) {
            html += '<p style="color:#666;font-size:13px">No chapters yet. Click Add to create one.</p>';
        } else {
            chapters.forEach(function(ch, i) {
                html += '<div class="chapter-row">';
                html += '<a href="#" onclick="openChapter(' + i + ');return false">📕 ' + escapeHtml(ch) + '</a>';
                html += '<button class="btn btn-danger btn-sm" onclick="deleteChapter(' + i + ')">🗑</button>';
                html += '</div>';
            });
        }
        html += '</div>';
        document.getElementById('content').innerHTML = html;
    });
};

loadChapters();
</script>
</body>
</html>
)rawliteral";
    return page;
}

void startReaderWeb() {
    if (webActive) return;

    Serial.println("📖 Starting E-Reader web server...");

    WiFi.disconnect(true);
    delay(100);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(READER_AP_SSID, READER_AP_PASS);
    delay(200);

    IPAddress ip = WiFi.softAPIP();
    Serial.printf("📡 AP: %s  Pass: %s\n", READER_AP_SSID, READER_AP_PASS);
    Serial.printf("🌐 URL: http://%s/\n", ip.toString().c_str());

    // ---------- ROUTES ----------
    readerServer.on("/", []() {
        readerServer.send(200, "text/html", buildWebPage());
    });

    // List chapters
    readerServer.on("/api/chapters", []() {
        loadChapters();
        DynamicJsonDocument doc(2048);
        JsonArray arr = doc.to<JsonArray>();
        for (int i = 0; i < chapterCount; i++) arr.add(chapters[i]);
        String out;
        serializeJson(doc, out);
        readerServer.send(200, "application/json", out);
    });

    // Add chapter
    readerServer.on("/api/add_chapter", HTTP_POST, []() {
        String name = readerServer.arg("plain");
        name.trim();
        if (name.length() == 0) {
            readerServer.send(400, "text/plain", "Empty name");
            return;
        }
        if (chapterCount >= MAX_CHAPTERS) {
            readerServer.send(400, "text/plain", "Max chapters reached");
            return;
        }
        addChapter(name);
        readerServer.send(200, "text/plain", "OK");
    });

    // Delete chapter
    readerServer.on("/api/delete_chapter", HTTP_POST, []() {
        int ch = readerServer.arg("ch").toInt();
        if (ch < 0 || ch >= chapterCount) {
            readerServer.send(400, "text/plain", "Invalid chapter");
            return;
        }
        // Delete all topic files
        loadTopics(ch);
        for (int i = 0; i < topicCount; i++) {
            String path = "/ch" + String(ch + 1) + "_" + String(i + 1) + ".txt";
            if (SPIFFS.exists(path)) SPIFFS.remove(path);
        }
        // Delete topic list file
        String topicPath = "/ch" + String(ch + 1) + ".json";
        if (SPIFFS.exists(topicPath)) SPIFFS.remove(topicPath);

        // Shift remaining chapters down
        for (int i = ch; i < chapterCount - 1; i++) chapters[i] = chapters[i + 1];
        chapterCount--;
        saveChapters();

        readerServer.send(200, "text/plain", "OK");
    });

    // List topics
    readerServer.on("/api/topics", []() {
        int ch = readerServer.arg("ch").toInt();
        loadTopics(ch);
        DynamicJsonDocument doc(2048);
        JsonArray arr = doc.to<JsonArray>();
        for (int i = 0; i < topicCount; i++) arr.add(topics[i]);
        String out;
        serializeJson(doc, out);
        readerServer.send(200, "application/json", out);
    });

    // Get topic name
    readerServer.on("/api/topic_name", []() {
        int ch = readerServer.arg("ch").toInt();
        int topic = readerServer.arg("topic").toInt();
        loadTopics(ch);
        if (topic >= 0 && topic < topicCount)
            readerServer.send(200, "text/plain", topics[topic]);
        else
            readerServer.send(404, "text/plain", "Not found");
    });

    // Add topic
    readerServer.on("/api/add_topic", HTTP_POST, []() {
        int ch = readerServer.arg("ch").toInt();
        String name = readerServer.arg("plain");
        name.trim();
        if (name.length() == 0 || ch < 0 || ch >= chapterCount) {
            readerServer.send(400, "text/plain", "Invalid");
            return;
        }
        loadTopics(ch);
        if (topicCount >= MAX_TOPICS) {
            readerServer.send(400, "text/plain", "Max topics reached");
            return;
        }
        topics[topicCount++] = name;
        saveTopics(ch);
        // Create empty content file
        String path = "/ch" + String(ch + 1) + "_" + String(topicCount) + ".txt";
        File f = SPIFFS.open(path, FILE_WRITE);
        if (f) { f.print("New topic content"); f.close(); }
        readerServer.send(200, "text/plain", "OK");
    });

    // Delete topic
    readerServer.on("/api/delete_topic", HTTP_POST, []() {
        int ch = readerServer.arg("ch").toInt();
        int topic = readerServer.arg("topic").toInt();
        if (ch < 0 || ch >= chapterCount || topic < 0) {
            readerServer.send(400, "text/plain", "Invalid");
            return;
        }
        loadTopics(ch);
        if (topic >= topicCount) {
            readerServer.send(400, "text/plain", "Invalid topic");
            return;
        }
        // Shift remaining topics down
        for (int i = topic; i < topicCount - 1; i++) topics[i] = topics[i + 1];
        topicCount--;
        saveTopics(ch);

        // Rename content files (simple approach: delete old, keep track)
        // Just delete the content file for this topic
        String path = "/ch" + String(ch + 1) + "_" + String(topic + 1) + ".txt";
        if (SPIFFS.exists(path)) SPIFFS.remove(path);

        readerServer.send(200, "text/plain", "OK");
    });

    // Rename topic
    readerServer.on("/api/rename_topic", HTTP_POST, []() {
        int ch = readerServer.arg("ch").toInt();
        int topic = readerServer.arg("topic").toInt();
        String name = readerServer.arg("plain");
        name.trim();
        loadTopics(ch);
        if (topic >= 0 && topic < topicCount && name.length() > 0) {
            topics[topic] = name;
            saveTopics(ch);
            readerServer.send(200, "text/plain", "OK");
        } else {
            readerServer.send(400, "text/plain", "Invalid");
        }
    });

    // Get content
    readerServer.on("/api/content", []() {
        int ch = readerServer.arg("ch").toInt();
        int topic = readerServer.arg("topic").toInt();
        String path = "/ch" + String(ch + 1) + "_" + String(topic + 1) + ".txt";
        if (!SPIFFS.exists(path)) {
            readerServer.send(200, "text/plain", "");
            return;
        }
        File f = SPIFFS.open(path, FILE_READ);
        String content = f.readString();
        f.close();
        readerServer.send(200, "text/plain", content);
    });

    // Save content
    readerServer.on("/api/save_content", HTTP_POST, []() {
        int ch = readerServer.arg("ch").toInt();
        int topic = readerServer.arg("topic").toInt();
        String content = readerServer.arg("plain");
        String path = "/ch" + String(ch + 1) + "_" + String(topic + 1) + ".txt";
        File f = SPIFFS.open(path, FILE_WRITE);
        if (f) {
            f.print(content);
            f.close();
            readerServer.send(200, "text/plain", "OK");
        } else {
            readerServer.send(500, "text/plain", "Write failed");
        }
    });

    readerServer.onNotFound([]() {
        readerServer.sendHeader("Location", "/", true);
        readerServer.send(302, "text/plain", "");
    });

    readerServer.begin();
    webActive = true;

    showPopupMessage("📖 Web Editor", "SSID: ESP32-Reader", "Pass: 12345678");
    delay(2000);
}

void stopReaderWeb() {
    if (!webActive) return;
    readerServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    webActive = false;
    Serial.println("📖 Web server stopped");
    showPopupMessage("📖 Web Stopped", "", "");
    delay(600);
}

void handleReaderWeb() {
    if (webActive) readerServer.handleClient();
}

// =================================================
// BUTTON HANDLING
// =================================================
void handleReaderButtons() {
    bool up   = isButtonPressed(BTN_UP);
    bool down = isButtonPressed(BTN_DOWN);
    bool sel  = isButtonPressed(BTN_SELECT);
    bool back = isButtonPressed(BTN_BACK);

    if (up) {
        if (readerScreen == READER_MAIN && readerCursor > 0) readerCursor--;
        else if (readerScreen == READER_CHAPTERS && selectedChapter > 0) selectedChapter--;
        else if (readerScreen == READER_TOPICS && selectedTopic > 0) selectedTopic--;
        else if (readerScreen == READER_READ && scrollPosition > 0) scrollPosition--;

        if (readerScreen == READER_READ) displayContent();
        else if (readerScreen == READER_CHAPTERS) displayChapters();
        else if (readerScreen == READER_TOPICS) displayTopics();
        else displayReaderMenu();
        return;
    }

    if (down) {
        if (readerScreen == READER_MAIN && readerCursor < 2) readerCursor++;
        else if (readerScreen == READER_CHAPTERS && selectedChapter < chapterCount - 1) selectedChapter++;
        else if (readerScreen == READER_TOPICS && selectedTopic < topicCount - 1) selectedTopic++;
        else if (readerScreen == READER_READ && scrollPosition + LINES_PER_SCREEN < lineCount) scrollPosition++;

        if (readerScreen == READER_READ) displayContent();
        else if (readerScreen == READER_CHAPTERS) displayChapters();
        else if (readerScreen == READER_TOPICS) displayTopics();
        else displayReaderMenu();
        return;
    }

    if (sel) {
        if (readerScreen == READER_MAIN) {
            if (readerCursor == 0) {
                loadChapters();  // reload in case web added
                readerScreen = READER_CHAPTERS;
                selectedChapter = 0;
                readerScrollTop = 0;
                displayChapters();
            } else if (readerCursor == 1) {
                // Start web editor
                startReaderWeb();
                displayReaderMenu();
            } else if (readerCursor == 2) {
                exitModule();
                return;
            }
        }
        else if (readerScreen == READER_CHAPTERS) {
            currentChapter = chapters[selectedChapter];
            loadTopics(selectedChapter);
            readerScreen = READER_TOPICS;
            selectedTopic = 0;
            readerScrollTop = 0;
            displayTopics();
        }
        else if (readerScreen == READER_TOPICS) {
            loadContent(selectedChapter, selectedTopic);
            readerScreen = READER_READ;
            scrollPosition = 0;
            displayContent();
        }
        return;
    }

    if (back) {
        // Stop web server if active
        if (webActive) {
            stopReaderWeb();
            displayReaderMenu();
            return;
        }
        if (readerScreen == READER_MAIN) {
            exitModule();
            return;
        }
        else if (readerScreen == READER_CHAPTERS) {
            readerScreen = READER_MAIN;
            readerCursor = 0;
            displayReaderMenu();
        }
        else if (readerScreen == READER_TOPICS) {
            readerScreen = READER_CHAPTERS;
            readerScrollTop = 0;
            displayChapters();
        }
        else if (readerScreen == READER_READ) {
            rtc_lastChapter   = selectedChapter;
            rtc_lastTopic     = selectedTopic;
            rtc_lastScrollPos = scrollPosition;
            rtc_hasResumeData = true;
            readerScreen = READER_TOPICS;
            readerScrollTop = 0;
            displayTopics();
        }
        return;
    }
}

// =================================================
// SETUP, LOOP, CLEANUP
// =================================================
void ereaderSetup() {
    Serial.println("📖 E-Reader Module");
    Serial.println("================================");

    if (!SPIFFS.begin(true)) {
        Serial.println("❌ SPIFFS mount failed");
        return;
    }

    if (!SPIFFS.exists("/chapters.json")) {
        addChapter("Getting Started");
        addChapter("User Guide");
        addChapter("Advanced");
    }
    loadChapters();

    readerScreen    = READER_MAIN;
    readerCursor    = 0;
    readerScrollTop = 0;
    selectedChapter = 0;
    selectedTopic   = 0;
    scrollPosition  = 0;
    ereaderActive   = true;
    webActive       = false;

    if (rtc_hasResumeData && rtc_lastChapter < chapterCount) {
        selectedChapter = rtc_lastChapter;
        selectedTopic   = rtc_lastTopic;
        scrollPosition  = rtc_lastScrollPos;
        currentChapter  = chapters[selectedChapter];
        loadTopics(selectedChapter);
        loadContent(selectedChapter, selectedTopic);
        readerScreen = READER_READ;
    }

    if (readerScreen == READER_READ) {
        displayContent();
    } else {
        displayReaderMenu();
    }

    Serial.printf("📚 Loaded %d chapters\n", chapterCount);
    Serial.println("================================");
}

void ereaderLoop() {
    // Handle web requests first (if active)
    if (webActive) handleReaderWeb();

    if (drawPopupIfActive()) {
        delay(50);
        return;
    }

    handleReaderButtons();
    delay(10);
}

void ereaderCleanup() {
    Serial.println("🧹 E-Reader cleanup...");

    if (webActive) stopReaderWeb();

    if (readerScreen == READER_READ) {
        rtc_lastChapter   = selectedChapter;
        rtc_lastTopic     = selectedTopic;
        rtc_lastScrollPos = scrollPosition;
        rtc_hasResumeData = true;
    }

    readerScreen    = READER_MAIN;
    readerCursor    = 0;
    readerScrollTop = 0;
    ereaderActive   = false;
    clearPopup();

    Serial.println("✅ E-Reader cleanup complete");
}