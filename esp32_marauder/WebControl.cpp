#include "WebControl.h"

#ifdef MARAUDER_WEB_CONTROL

#include "CommandLine.h"
#include "EvilPortal.h"
#include "ReconMission.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <WiFi.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#ifdef MARAUDER_WEB_OLED_JOYSTICK
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Wire.h>
#endif

extern AsyncWebServer server;      // Defined by EvilPortal.cpp (shared port 80).
extern CommandLine cli_obj;
extern ReconMission recon_obj;

namespace {

constexpr const char* kControlSsid = "ajaib";
constexpr const char* kControlPassword = "ajaib123";
const IPAddress kControlIp(192, 168, 4, 1);
constexpr uint8_t kBootPin = 0;
constexpr uint8_t kLedPin = 2;       // DevKit onboard blue LED
constexpr size_t kMaxCommandLength = 240;
constexpr int kMaxSsidList = 100;
constexpr int kMaxApList = 80;

#ifdef MARAUDER_WEB_OLED_JOYSTICK
constexpr uint8_t kOledSdaPin = 21;
constexpr uint8_t kOledSclPin = 22;
constexpr uint8_t kOledAddress = 0x3C;
constexpr uint8_t kJoyVrxPin = 34;
constexpr uint8_t kJoyVryPin = 35;
constexpr uint8_t kJoySwPin = 32;
constexpr uint8_t kLedRedPin = 26;
constexpr uint8_t kLedBluePin = 27;
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
#endif

SemaphoreHandle_t web_mutex = nullptr;

struct MutexGuard {
  bool locked = false;
  explicit MutexGuard(TickType_t timeout = pdMS_TO_TICKS(500)) {
    if (web_mutex) locked = xSemaphoreTakeRecursive(web_mutex, timeout) == pdTRUE;
  }
  ~MutexGuard() {
    if (locked) xSemaphoreGiveRecursive(web_mutex);
  }
};

String webMacToString(const uint8_t mac[6]) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

bool macEqual(const uint8_t a[6], const uint8_t b[6]) {
  for (int i = 0; i < 6; i++) if (a[i] != b[i]) return false;
  return true;
}

String firstToken(const String& command) {
  String c = command;
  c.trim();
  int sp = c.indexOf(' ');
  String tok = sp >= 0 ? c.substring(0, sp) : c;
  tok.toLowerCase();
  return tok;
}

String secondToken(const String& command) {
  String c = command;
  c.trim();
  int sp = c.indexOf(' ');
  if (sp < 0) return "";
  String rest = c.substring(sp + 1);
  rest.trim();
  int sp2 = rest.indexOf(' ');
  String tok = sp2 >= 0 ? rest.substring(0, sp2) : rest;
  tok.toLowerCase();
  return tok;
}

// Split a chained command ("join ...; pingscan") on ';' outside quotes.
int splitSegments(const String& command, String segments[], int max_segments) {
  int count = 0;
  bool in_quote = false;
  String cur;
  for (size_t i = 0; i < command.length(); i++) {
    char ch = command.charAt(i);
    if (ch == '"') in_quote = !in_quote;
    if (ch == ';' && !in_quote) {
      cur.trim();
      if (cur.length() && count < max_segments) segments[count++] = cur;
      cur = "";
    } else {
      cur += ch;
    }
  }
  cur.trim();
  if (cur.length() && count < max_segments) segments[count++] = cur;
  return count;
}

bool isInstantSegment(const String& segment) {
  const String tok = firstToken(segment);
  static const char* instant[] = {
    "help", "list", "info", "select", "ssid", "settings", "channel",
    "clearlist", "save", "load", "add", "led", "brightness", "geofence",
    "ls", "protocolinfo", "randapmac", "randstamac", "cloneapmac",
    "clonestamac", "stopscan"
  };
  for (const char* name : instant) {
    if (tok == name) return true;
  }
  if (tok == "recon") {
    const String sub = secondToken(segment);
    return sub == "" || sub == "status" || sub == "stop";
  }
  if (tok == "evilportal") {
    return segment.indexOf("start") < 0;
  }
  if (tok == "csimotion") {
    return secondToken(segment) == "status";
  }
  return false;
}

bool commandNeedsRadio(const String& command) {
  if (firstToken(command) == "webscanap") return true;
  String segments[4];
  const int n = splitSegments(command, segments, 4);
  for (int i = 0; i < n; i++) {
    if (!isInstantSegment(segments[i])) return true;
  }
  return false;
}

void sendJson(AsyncWebServerRequest* request, int code, const String& body) {
  AsyncWebServerResponse* response =
      request->beginResponse(code, "application/json", body);
  response->addHeader("Cache-Control", "no-store");
  request->send(response);
}

String jsonMessage(bool ok, const String& message) {
  DynamicJsonDocument doc(768);
  doc["ok"] = ok;
  doc["message"] = message;
  String out;
  serializeJson(doc, out);
  return out;
}

int selectedSsidCount() {
  int n = 0;
  if (ssids) for (int i = 0; i < ssids->size(); i++) if (ssids->get(i).selected) n++;
  return n;
}
int selectedApCount() {
  int n = 0;
  if (access_points) for (int i = 0; i < access_points->size(); i++) if (access_points->get(i).selected) n++;
  return n;
}

// Truncate to a byte budget without leaving a split UTF-8 sequence behind.
String truncateUtf8Bytes(String s, size_t max_bytes) {
  if (s.length() <= max_bytes) return s;
  s = s.substring(0, max_bytes);
  while (s.length() > 0) {
    const uint8_t last = (uint8_t)s.charAt(s.length() - 1);
    if (last < 0x80) break;
    // Drop trailing continuation bytes, then a dangling lead byte.
    size_t i = s.length();
    while (i > 0 && ((uint8_t)s.charAt(i - 1) & 0xC0) == 0x80) i--;
    if (i == 0) { s = ""; break; }
    const uint8_t lead = (uint8_t)s.charAt(i - 1);
    const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (s.length() - (i - 1) >= need) break;
    s = s.substring(0, i - 1);
  }
  s.trim();
  return s;
}

bool addSsidEntry(const String& essid, bool selected, bool& already_existed) {
  already_existed = false;
  if (!ssids || essid.length() == 0 || essid.length() > 32) return false;
  for (int i = 0; i < ssids->size(); i++) {
    if (ssids->get(i).essid == essid) {
      already_existed = true;
      if (selected && !ssids->get(i).selected) {
        ssid s = ssids->get(i);
        s.selected = true;
        ssids->set(i, s);
      }
      return true;
    }
  }
  if (ssids->size() >= kMaxSsidList) return false;
  ssid s;
  s.essid = essid;
  s.channel = (uint8_t)random(1, 14);
  for (int i = 0; i < 6; i++) s.bssid[i] = (uint8_t)random(256);
  s.bssid[0] = (s.bssid[0] & 0xFE) | 0x02;  // locally administered, unicast
  s.selected = selected;
  return ssids->add(s);
}

uint8_t mapSecurity(wifi_auth_mode_t mode) {
  switch (mode) {
    case WIFI_AUTH_OPEN: return WIFI_SECURITY_OPEN;
    case WIFI_AUTH_WEP: return WIFI_SECURITY_WEP;
    case WIFI_AUTH_WPA_PSK: return WIFI_SECURITY_WPA;
    case WIFI_AUTH_WPA2_PSK: return WIFI_SECURITY_WPA2;
    case WIFI_AUTH_WPA_WPA2_PSK: return WIFI_SECURITY_WPA_WPA2_MIXED;
    case WIFI_AUTH_WPA2_ENTERPRISE: return WIFI_SECURITY_WPA2_ENTERPRISE;
    case WIFI_AUTH_WPA3_PSK: return WIFI_SECURITY_WPA3;
    case WIFI_AUTH_WPA2_WPA3_PSK: return WIFI_SECURITY_WPA3;
    case WIFI_AUTH_WAPI_PSK: return WIFI_SECURITY_WAPI;
    default: return WIFI_SECURITY_UNKNOWN;
  }
}

String truncUi(String s, size_t n) {
  if (s.length() <= n) return s;
  if (n <= 1) return s.substring(0, n);
  return s.substring(0, n - 1) + "~";
}

const char kIndexHtml[] PROGMEM = R"HTML(<!doctype html>
<html lang="id"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Marauder Web Control</title>
<style>
:root{color-scheme:light;--bg:#f2f8f3;--card:#fff;--ink:#17301f;--mut:#5d7464;--line:#d8eadc;--grn:#16a34a;--grn2:#0b7a37;--soft:#e8f6ec;--red:#c62828;--amber:#fff7e0}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--ink)}
header{position:sticky;top:0;z-index:9;background:rgba(255,255,255,.96);border-bottom:3px solid var(--grn);padding:12px 16px}
h1{font-size:20px;margin:0;color:var(--grn2)} .sub{color:var(--mut);font-size:13px;margin-top:2px}
main{max-width:760px;margin:0 auto;padding:14px 12px 90px}
.card{background:var(--card);border:1px solid var(--line);border-radius:16px;padding:16px;margin:0 0 14px;box-shadow:0 2px 10px rgba(20,90,45,.06)}
.card h2{font-size:17px;margin:0 0 6px}.hint{color:var(--mut);font-size:13px;line-height:1.45;margin:4px 0 12px}
.pills{display:flex;gap:6px;flex-wrap:wrap}.pill{background:var(--soft);color:var(--grn2);border:1px solid var(--line);padding:4px 10px;border-radius:99px;font-size:12px;font-weight:600}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}.grow{flex:1}
input,button,select{font:inherit;border-radius:11px;border:1px solid #bcd8c3;background:#fff;color:var(--ink);padding:11px 12px}
input[type=text]{width:100%}input[type=number]{width:82px;text-align:center}
button{background:var(--grn);border-color:var(--grn);color:#fff;font-weight:700;cursor:pointer;min-height:44px}
button:active{transform:scale(.98)}button.secondary{background:#fff;color:var(--grn2)}button.soft{background:var(--soft);color:var(--grn2);border-color:var(--line)}
button.danger{background:var(--red);border-color:var(--red)}button.big{width:100%;font-size:17px;padding:15px}
button:disabled{opacity:.45}.seg{display:flex;gap:6px}.seg button{background:#fff;color:var(--grn2);padding:8px 12px;min-height:40px}.seg button.on{background:var(--grn);color:#fff}
.item{display:flex;gap:12px;align-items:center;width:100%;text-align:left;background:#fff;color:var(--ink);border:1.5px solid var(--line);border-radius:14px;padding:13px;margin:0 0 9px;font-weight:400}
.item.sel{border-color:var(--grn);background:var(--soft)}
.box{flex:0 0 26px;width:26px;height:26px;border:2px solid #9fc7aa;border-radius:8px;display:grid;place-items:center;color:#fff;font-weight:900}
.item.sel .box{background:var(--grn);border-color:var(--grn)}
.item b{font-size:16px;word-break:break-word}.meta{color:var(--mut);font-size:12px;margin-top:3px;line-height:1.5}.mono{font-family:ui-monospace,Menlo,monospace;font-size:12px}
.rssi{margin-left:auto;text-align:right;color:var(--grn2);font-weight:800;white-space:nowrap}.empty{color:var(--mut);background:#f7fbf7;border:1px dashed var(--line);border-radius:12px;padding:14px;text-align:center}
details.card{padding:0;overflow:hidden}details>summary{cursor:pointer;font-weight:800;font-size:16px;padding:16px;list-style:none}details>summary::-webkit-details-marker{display:none}
details .inside{padding:0 16px 16px}.tool{display:flex;gap:10px;align-items:center;border-top:1px solid var(--line);padding:12px 0}.tool:first-child{border-top:0}
.tool .grow b{display:block}.tool .grow span{color:var(--mut);font-size:12px}.tool input{width:68px;padding:9px 6px}.tool button{padding:9px 14px}
.tabs{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:12px}.tabs button{background:#fff;color:var(--grn2);min-height:40px;padding:8px 11px}.tabs button.on{background:var(--grn);color:#fff}
pre{white-space:pre-wrap;word-break:break-word;background:#f4faf5;border:1px solid var(--line);border-radius:12px;padding:11px;max-height:240px;overflow:auto;font-size:12px}
#toast{position:fixed;left:50%;bottom:18px;transform:translate(-50%,90px);background:#17301f;color:#fff;padding:12px 16px;border-radius:99px;box-shadow:0 8px 28px rgba(0,0,0,.25);transition:.25s;z-index:30;max-width:92vw;text-align:center}
#toast.show{transform:translate(-50%,0)}
#modal{position:fixed;inset:0;background:rgba(10,35,18,.45);display:none;place-items:end center;z-index:20;padding:14px}
#modal.show{display:grid}.sheet{background:#fff;border-radius:18px;padding:18px;width:100%;max-width:520px}.sheet h3{margin:0 0 8px}.sheet p{color:var(--mut);line-height:1.5}
.warn{background:var(--amber);border-color:#ecd28a}
@media(max-width:520px){.tool{align-items:flex-start}.tool .grow{min-width:130px}header{padding:11px 13px}}
</style></head><body>
<header><h1>Marauder Web Control</h1><div class="sub" id="statusline">Memuat status…</div></header>
<main>
<section class="card"><div class="pills" id="pills"></div>
<p class="hint" id="lastresult" style="margin-bottom:0">Siap.</p></section>

<section class="card"><h2>1 · Scan AP</h2>
<p class="hint">Tombol utama ini scan aktif, hasilnya langsung masuk daftar AP di bawah. Wi-Fi <b>ajaib</b> mati sebentar, lalu hidup lagi sendiri. Sambungkan ulang HP ke <b>ajaib</b> kalau belum nyambung.</p>
<div class="row" style="margin-bottom:12px"><span class="hint" style="margin:0">Batas tunggu</span>
<div class="seg" id="scanseg"></div><input type="number" id="scansec" min="5" max="120" value="30"><span>detik</span></div>
<button class="big" onclick="askRun('webscanap',val('scansec'),'Scan AP')">Scan AP sekarang</button>
<div class="row" style="margin-top:10px"><button class="secondary grow" onclick="askRun('scanall',30,'Scan AP + station')">Scan AP + station (promiscuous)</button>
<button class="soft" onclick="refresh(true)">Refresh</button></div>
<p class="hint">Scan AP + station memakai mode promiscuous Marauder dan berjalan penuh sesuai timer; station hanya terlihat kalau ada trafik data.</p></section>

<section class="card"><h2>2 · Hasil AP <span id="apcount" class="pill"></span></h2>
<p class="hint">Tap kartu AP untuk memilih / membatalkan. Yang hijau berarti terpilih.</p>
<input type="text" id="apsearch" placeholder="Cari nama AP / BSSID…" oninput="renderAps()">
<div class="row" style="margin:10px 0"><button class="soft" onclick="selectAll('ap',true)">Pilih semua</button>
<button class="soft" onclick="selectAll('ap',false)">Bersihkan pilihan</button>
<button class="secondary" onclick="instant('clearlist -a')">Hapus daftar</button></div>
<div id="aps"></div></section>

<section class="card"><h2>3 · Beacon spam dari SSID manual</h2>
<p class="hint">Tulis nama dasar, tentukan jumlah, lalu generate. Contoh: <b>Profesor</b> × 5 menjadi Profesor, Profesor 1, Profesor 2, dan seterusnya. Hasil generate otomatis terpilih.</p>
<input type="text" id="ssidbase" maxlength="32" placeholder="Nama SSID manual, mis. Profesor">
<div class="row" style="margin:10px 0"><label>Jumlah <input type="number" id="ssidcount" min="1" max="50" value="10"></label>
<button class="grow" onclick="generateManual()">Generate dari SSID manual</button></div>
<div class="row"><button class="secondary grow" onclick="addOneSsid()">Tambah 1 saja</button>
<button class="secondary grow" onclick="randomSsid()">Generate 20 acak</button></div>
<h2 style="margin-top:20px">SSID terpilih <span id="ssidcountpill" class="pill"></span></h2>
<p class="hint">Tap SSID untuk memilih / membatalkan.</p>
<div class="row" style="margin-bottom:10px"><button class="soft" onclick="selectAll('ssid',true)">Pilih semua</button>
<button class="soft" onclick="selectAll('ssid',false)">Bersihkan pilihan</button>
<button class="secondary" onclick="instant('clearlist -s')">Hapus daftar</button></div>
<div id="ssids"></div>
<div class="row" style="margin:12px 0"><span class="hint" style="margin:0">Durasi</span><div class="seg" id="beaconseg"></div>
<input type="number" id="beaconsec" min="1" max="3600" value="20"><span>detik</span></div>
<button class="big" onclick="beaconSelected()">Beacon spam SSID terpilih</button>
<button class="secondary" style="width:100%;margin-top:9px" onclick="askRun('attack -t beacon -r',val('beaconsec'),'Beacon spam acak')">Beacon spam acak</button></section>

<div id="toolgroups"></div>

<section class="card"><h2>Hasil lain</h2><div class="tabs" id="tabs"></div><div id="others"></div>
<div class="row" style="margin-top:10px"><button class="soft" onclick="instant('clearlist -c')">Clear station</button></div></section>

<details class="card"><summary>Lanjutan · CLI, channel, log</summary><div class="inside">
<p class="hint">Perintah custom CLI Marauder. Rantai dengan titik koma, maks 4 perintah.</p>
<input type="text" id="custom" placeholder="mis. sniffpmkid -c 6">
<div class="row" style="margin:10px 0"><label>Timer <input type="number" id="customsec" min="1" max="3600" value="30"> detik</label>
<button class="grow" onclick="askRun(document.getElementById('custom').value.trim(),val('customsec'),'Perintah custom')">Jalankan</button></div>
<div class="row"><label>Channel <input type="number" id="channel" min="1" max="13" value="1"></label>
<button class="secondary" onclick="setChannel()">Set channel</button>
<button class="secondary" onclick="instant('stopscan')">Stop scan</button>
<button class="danger" onclick="reboot()">Reboot</button></div>
<p class="hint">Tahan tombol BOOT di ESP32 ±1 detik untuk emergency stop saat tool berjalan. LED biru kedip 2× cepat lalu jeda selama tool kerja.</p>
<h2>Log kejadian</h2><pre id="log">—</pre>
</div></details>
</main>
<div id="toast"></div>
<div id="modal"><div class="sheet"><h3 id="mtitle"></h3><p id="mbody"></p>
<div class="row"><button class="secondary grow" onclick="closeModal()">Batal</button>
<button class="grow" id="mok">Jalankan</button></div></div></div>
<script>
const TOOLS=[
["Wi-Fi sniff","Sniff beacon","sniffbeacon",30,"Dengar beacon AP (tidak mengisi daftar AP)."],
["Wi-Fi sniff","Sniff probe","sniffprobe",30,"Probe request dari client."],
["Wi-Fi sniff","Sniff deauth","sniffdeauth",30,"Deteksi frame deauthentication."],
["Wi-Fi sniff","Sniff PMKID/EAPOL","sniffpmkid",60,"Capture di channel terpilih."],
["Wi-Fi sniff","Sniff Pwnagotchi","sniffpwn",30,"Deteksi Pwnagotchi."],
["Wi-Fi sniff","Sniff raw","sniffraw",15,"Capture raw frame."],
["Wi-Fi sniff","Sniff SAE","sniffsae",30,"Capture SAE commit."],
["Wi-Fi sniff","Sniff multi-SSID","sniffmultissid",30,"Deteksi AP multi-SSID."],
["Wi-Fi sniff","Sniff PineScan","sniffpinescan",30,"Deteksi Wi-Fi Pineapple."],
["Wi-Fi sniff","Packet count","packetcount",15,"Hitung paket per channel."],
["Wi-Fi sniff","MAC track","mactrack",30,"Lacak MAC yang terlihat."],
["Wi-Fi sniff","Recon Wi-Fi","recon wifi",60,"Mode recon Wi-Fi."],
["Wi-Fi attack","Deauth target terpilih","attack -t deauth",15,"Butuh AP/station terpilih."],
["Wi-Fi attack","Beacon spam AP terpilih","attack -t beacon -a",20,"Pakai nama AP yang dipilih."],
["Wi-Fi attack","Probe spam","attack -t probe",15,"Butuh target terpilih."],
["Wi-Fi attack","Rickroll beacon","attack -t rickroll",20,"Beacon Rickroll."],
["Wi-Fi attack","Bad message","attack -t badmsg",15,"Butuh target terpilih."],
["Wi-Fi attack","Sleep","attack -t sleep",15,"Butuh target terpilih."],
["Wi-Fi attack","Quiet","attack -t quiet",15,"Butuh target terpilih."],
["Wi-Fi attack","CSA","attack -t csa",15,"Channel Switch Announcement."],
["Wi-Fi attack","SAE","attack -t sae",15,"SAE attack."],
["Wi-Fi attack","Evil Portal","evilportal -c start",60,"Butuh konfigurasi AP/HTML; tanpa SD HTML file tidak tersedia."],
["Bluetooth","Sniff BLE","sniffbt",30,"Scan perangkat BLE."],
["Bluetooth","Sniff AirTag","sniffbt -t airtag",30,"Deteksi AirTag/FindMy."],
["Bluetooth","Sniff Flipper","sniffbt -t flipper",30,"Deteksi Flipper Zero."],
["Bluetooth","Sniff Flock","sniffbt -t flock",30,"Deteksi Flock."],
["Bluetooth","Sniff Meta","sniffbt -t meta",30,"Deteksi perangkat Meta."],
["Bluetooth","Sniff skimmer","sniffskim",30,"Deteksi BLE skimmer."],
["Bluetooth","Recon BLE","recon ble",60,"Mode recon BLE."],
["Bluetooth","BLE spam semua","blespam -t all",20,"Advertisement spam semua tipe."],
["Bluetooth","BLE spam SourApple","blespam -t sourapple",20,"Apple popup spam."],
["Bluetooth","BLE spam Google","blespam -t google",20,"Google Fast Pair spam."],
["Bluetooth","BLE spam Samsung","blespam -t samsung",20,"Samsung spam."],
["Bluetooth","BLE spam Windows","blespam -t windows",20,"Swift Pair spam."],
["Bluetooth","BLE spam Flipper","blespam -t flipper",20,"Flipper BLE spam."]];
let state=null,tab="stations",pendingRun=null,toastTimer=0;
const $=id=>document.getElementById(id);
const val=id=>Math.max(1,Math.min(3600,parseInt($(id).value)||30));
function esc(s){return String(s??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]))}
function toast(msg){const t=$("toast");t.textContent=msg;t.classList.add("show");clearTimeout(toastTimer);toastTimer=setTimeout(()=>t.classList.remove("show"),3200)}
async function post(path,data,quiet=false){
 try{const r=await fetch(path,{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:new URLSearchParams(data)});
 const j=await r.json().catch(()=>({ok:false,message:"Respons tidak valid"}));
 if(!quiet||!j.ok)toast(j.message||(j.ok?"OK":"Gagal")); return j;
 }catch(e){toast("Tidak terhubung ke ESP32");return{ok:false,message:"offline"}}
}
function askRun(cmd,sec,title){
 cmd=String(cmd||"").trim(); if(!cmd){toast("Perintah kosong");return}
 sec=Math.max(1,Math.min(3600,parseInt(sec)||30)); pendingRun={cmd,sec};
 $("mtitle").textContent=title||cmd;
 $("mbody").innerHTML="Jalankan <b>"+esc(cmd)+"</b> selama <b>"+sec+" detik</b>?<br>Wi-Fi <b>ajaib</b> akan mati selama tool jalan, lalu hidup lagi otomatis di 192.168.4.1.";
 $("modal").classList.add("show");
}
function closeModal(){$("modal").classList.remove("show");pendingRun=null}
$("mok").onclick=async()=>{if(!pendingRun)return;const p=pendingRun;closeModal();const j=await post("/api/run",{cmd:p.cmd,seconds:p.sec});if(j.ok)setTimeout(()=>refresh(),1500)};
async function instant(cmd){const j=await post("/api/run",{cmd,seconds:1});if(j.ok)setTimeout(refresh,350)}
function seg(id,input,vals){$(id).innerHTML=vals.map(v=>`<button type="button" data-v="${v}" onclick="setSeg('${id}','${input}',${v})">${v}</button>`).join("");markSeg(id,input)}
function setSeg(id,input,v){$(input).value=v;markSeg(id,input)}
function markSeg(id,input){document.querySelectorAll("#"+id+" button").forEach(b=>b.classList.toggle("on",parseInt(b.dataset.v)===parseInt($(input).value)))}
["scansec","beaconsec"].forEach(id=>$(id).addEventListener("input",()=>markSeg(id==="scansec"?"scanseg":"beaconseg",id)));
seg("scanseg","scansec",[15,30,60]);seg("beaconseg","beaconsec",[10,20,30,60]);
function secName(sec){return({0:"Open",1:"WEP",2:"WPA",3:"WPA2",4:"WPA3",5:"WPA/WPA2",6:"WPA2-Ent",7:"WPA3-Ent",8:"WAPI"})[sec]||"?"}
function item(sel,title,meta,right,onclick){
 return `<button type="button" class="item ${sel?"sel":""}" ${onclick?`onclick="${onclick}"`:""}><span class="box">${sel?"✓":""}</span><span class="grow"><b>${title}</b><div class="meta">${meta}</div></span>${right?`<span class="rssi">${right}</span>`:""}</button>`;
}
function renderAps(){
 const q=($("apsearch").value||"").toLowerCase();
 const aps=(state?.aps||[]).filter(a=>!q||String(a.ssid).toLowerCase().includes(q)||String(a.bssid).toLowerCase().includes(q));
 const sel=(state?.aps||[]).filter(a=>a.sel).length;
 $("apcount").textContent=(state?.counts?.aps||0)+" AP · "+sel+" dipilih";
 $("aps").innerHTML=aps.length?aps.map(a=>{
  const hidden=!a.ssid||String(a.ssid).toLowerCase()===String(a.bssid).toLowerCase();
  return item(a.sel,esc(hidden?"(hidden)":a.ssid),`#${a.i} · CH ${a.ch} · ${secName(a.sec)} · station ${a.sta}<br><span class="mono">${esc(a.bssid)}</span>`,a.rssi+" dBm",`toggleSel('ap',${a.i},${a.sel?0:1})`);
 }).join(""):'<div class="empty">Belum ada AP. Tekan <b>Scan AP sekarang</b> di atas.</div>';
}
function renderSsids(){
 const ss=state?.ssids||[];const sel=ss.filter(s=>s.sel).length;
 $("ssidcountpill").textContent=ss.length+" SSID · "+sel+" dipilih";
 $("ssids").innerHTML=ss.length?ss.map(s=>item(s.sel,esc(s.ssid),`#${s.i} · CH ${s.ch}`,s.sel?"dipakai":"",`toggleSel('ssid',${s.i},${s.sel?0:1})`)).join("")
  :'<div class="empty">Belum ada SSID. Generate dari nama manual di atas.</div>';
}
async function toggleSel(type,index,value){
 const list=type==="ap"?state?.aps:type==="ssid"?state?.ssids:type==="sta"?state?.stations:state?.ble;
 const obj=(list||[]).find(x=>x.i===index); if(obj)obj.sel=!!value;
 renderAps();renderSsids();renderOthers();
 const j=await post("/api/select",{type,index,value},true); if(!j.ok)refresh();
}
async function selectAll(type,value){const j=await post("/api/select",{type,action:value?"all":"none"},true);if(j.ok){toast(value?"Semua dipilih":"Pilihan dibersihkan");refresh()}}
async function generateManual(){
 const name=$("ssidbase").value.trim(),count=Math.max(1,Math.min(50,parseInt($("ssidcount").value)||10));
 if(!name){toast("Isi nama SSID manual dulu");$("ssidbase").focus();return}
 const j=await post("/api/ssid",{mode:"manual-generate",name,count});if(j.ok)refresh();
}
async function addOneSsid(){const name=$("ssidbase").value.trim();if(!name){toast("Isi nama SSID dulu");return}
 const j=await post("/api/ssid",{mode:"add",name});if(j.ok)refresh()}
async function randomSsid(){const j=await post("/api/ssid",{mode:"random",count:20});if(j.ok)refresh()}
function beaconSelected(){
 const sel=(state?.ssids||[]).filter(s=>s.sel).length;
 if(!sel){toast("Belum ada SSID terpilih. Generate dulu, lalu tap SSID-nya.");return}
 askRun("attack -t beacon -l",val("beaconsec"),"Beacon spam "+sel+" SSID terpilih");
}
function renderTools(){
 const groups={};TOOLS.forEach((t,i)=>{(groups[t[0]]=groups[t[0]]||[]).push([t,i])});
 $("toolgroups").innerHTML=Object.entries(groups).map(([g,items],gi)=>
 `<details class="card" ${gi===0?"":""}><summary>${esc(g)} <span class="pill">${items.length} tool</span></summary><div class="inside">`+
 items.map(([t,i])=>`<div class="tool"><div class="grow"><b>${esc(t[1])}</b><span>${esc(t[4])}<br><span class="mono">${esc(t[2])}</span></span></div>
 <input type="number" id="t${i}" min="1" max="3600" value="${t[3]}" aria-label="Timer detik">
 <button onclick="askRun(TOOLS[${i}][2],val('t${i}'),TOOLS[${i}][1])">Run</button></div>`).join("")+"</div></details>").join("");
}
function renderOthers(){
 const tabs=[["stations","Station"],["ble","BLE"],["airtags","AirTag"],["flippers","Flipper"],["probes","Probe SSID"]];
 $("tabs").innerHTML=tabs.map(([k,n])=>`<button class="${tab===k?"on":""}" onclick="tab='${k}';renderOthers()">${n} (${(state?.[k]||[]).length})</button>`).join("");
 const d=state||{};let html="";
 if(tab==="stations")html=(d.stations||[]).map(s=>item(s.sel,esc(s.mac),`#${s.i} · AP #${s.ap} · paket ${s.packets}`,"",`toggleSel('sta',${s.i},${s.sel?0:1})`)).join("");
 if(tab==="ble")html=(d.ble||[]).map(b=>item(b.sel,esc(b.name||"(tanpa nama)"),`#${b.i} · ${esc(b.type||"BLE")}<br><span class="mono">${esc(b.mac)}</span>`,b.rssi+" dBm",`toggleSel('ble',${b.i},${b.sel?0:1})`)).join("");
 if(tab==="airtags")html=(d.airtags||[]).map(a=>item(false,esc(a.mac),`#${a.i}`,a.rssi+" dBm","")).join("");
 if(tab==="flippers")html=(d.flippers||[]).map(f=>item(false,esc(f.name||"Flipper"),`#${f.i} · <span class="mono">${esc(f.mac)}</span>`,f.rssi+" dBm","")).join("");
 if(tab==="probes")html=(d.probes||[]).map(p=>item(false,esc(p.ssid),`#${p.i} · request ${p.requests}`,"","")).join("");
 $("others").innerHTML=html||'<div class="empty">Kosong.</div>';
}
async function setChannel(){const j=await post("/api/channel",{value:$("channel").value});if(j.ok)refresh()}
async function reboot(){if(confirm("Reboot ESP32?"))await post("/api/reboot",{})}
async function refresh(manual=false){
 try{const r=await fetch("/api/state",{cache:"no-store"});state=await r.json();
  $("statusline").textContent=`${state.hardware} · Marauder ${state.version} · ${state.state}${state.variant?" · "+state.variant:""}`;
  $("pills").innerHTML=`<span class="pill">${state.state==="idle"?"Siap":"Tool jalan"}</span><span class="pill">AP ${state.counts.aps}</span><span class="pill">SSID ${state.counts.ssids} (${state.selected.ssids} dipilih)</span><span class="pill">BLE ${state.counts.ble}</span><span class="pill">Heap ${Math.round(state.freeHeap/1024)} KB</span>`;
  $("lastresult").textContent=state.lastResult||"Siap.";
  if(document.activeElement!==$("channel"))$("channel").value=state.channel;
  $("log").textContent=(state.events||[]).join("\n")||"—";
  renderAps();renderSsids();renderOthers(); if(manual)toast("Status diperbarui");
 }catch(e){$("statusline").textContent="Tidak terhubung — AP mungkin mati karena tool berjalan.";if(manual)toast("Belum terhubung ke ESP32")}
}
renderTools();refresh();setInterval(refresh,4000);
</script></body></html>)HTML";

} // namespace

WebControl web_control_obj;

void WebControl::addEvent(const String& message) {
  MutexGuard guard;
  const String line = "[" + String(millis() / 1000) + "s] " + message;
  events[event_head] = line;
  event_head = (event_head + 1) % EVENT_COUNT;
  if (event_size < EVENT_COUNT) event_size++;
  Serial.println("[WebControl] " + message);
  oled_dirty = true;
}

void WebControl::normalizeIdleRadioFlags() {
  // WiFiScan::main() treats any SoftAP as "wifi_connected". The control AP is
  // not a joined network, so keep Marauder's radio state clean while idle.
  wifi_scan_obj.wifi_connected = false;
  wifi_scan_obj.wifi_initialized = false;
  if (state == STATE_IDLE && wifi_scan_obj.currentScanMode == SHOW_INFO) {
    wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  }
}

bool WebControl::startAP() {
  if (WiFi.softAPIP() == kControlIp && WiFi.softAPSSID() == kControlSsid) {
    ap_active = true;
    normalizeIdleRadioFlags();
    return true;
  }
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(kControlIp, kControlIp, IPAddress(255, 255, 255, 0));
  const bool ok = WiFi.softAP(kControlSsid, kControlPassword, 1, false, 4);
  delay(150);
  ap_active = ok && WiFi.softAPIP() == kControlIp;
  normalizeIdleRadioFlags();
  addEvent(ap_active ? "AP kontrol aktif di 192.168.4.1"
                     : "GAGAL mengaktifkan AP kontrol");
  return ap_active;
}

void WebControl::prepareMarauderWifiStack() {
  // Arduino creates the default event loop and WIFI_AP_DEF/WIFI_STA_DEF
  // netifs for the control AP. Marauder's attack path only calls
  // esp_wifi_init(), so after a Wi-Fi driver deinit we must make sure that
  // infrastructure still exists before handing the radio to Marauder.
  // ESP_ERR_INVALID_STATE here simply means "already initialised".
  const esp_err_t netif_err = esp_netif_init();
  const esp_err_t event_err = esp_event_loop_create_default();
  esp_netif_t* ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  const bool ap_created = ap_netif == nullptr;
  if (!ap_netif) ap_netif = esp_netif_create_default_wifi_ap();
  esp_netif_t* sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  const bool sta_created = sta_netif == nullptr;
  if (!sta_netif) sta_netif = esp_netif_create_default_wifi_sta();
  addEvent(String("Siapkan stack Marauder: netif=") + esp_err_to_name(netif_err) +
           " event=" + esp_err_to_name(event_err) +
           " apNetif=" + (ap_netif ? (ap_created ? "dibuat" : "ada") : "GAGAL") +
           " staNetif=" + (sta_netif ? (sta_created ? "dibuat" : "ada") : "GAGAL"));
}

void WebControl::stopAPForTool(bool deinit_driver) {
  // Close HTTP first. For Marauder promiscuous/attack tools, deinit only
  // the Wi-Fi driver so Marauder's esp_wifi_init() starts fresh. Do NOT
  // esp_netif_deinit(): that destroys the Arduino default AP/STA netifs and
  // Marauder's attack path never recreates them, so esp_wifi_start() /
  // esp_wifi_80211_tx(WIFI_IF_AP) could fail silently and beacon spam sent
  // nothing while the control AP came back after the timer.
  server.end();
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(120);
  if (deinit_driver) {
    const esp_err_t promisc_err = esp_wifi_set_promiscuous(false);
    const esp_err_t stop_err = esp_wifi_stop();
    const esp_err_t deinit_err = esp_wifi_deinit();
    delay(180);
    addEvent(String("Driver Wi-Fi deinit: promisc=") +
             esp_err_to_name(promisc_err) + " stop=" + esp_err_to_name(stop_err) +
             " deinit=" + esp_err_to_name(deinit_err) +
             " (netif/event loop dipertahankan)");
    prepareMarauderWifiStack();
  }
  ap_active = false;
  wifi_scan_obj.wifi_connected = false;
  wifi_scan_obj.wifi_initialized = false;
  wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  addEvent(deinit_driver ? "AP kontrol mati, radio diserahkan ke Marauder"
                         : "AP kontrol dimatikan untuk scan AP aktif");
}

void WebControl::detachControlApOnly() {
  // A supposedly instant command already started a radio tool and owns the
  // driver now; only detach our HTTP/AP bookkeeping, never deinit under it.
  server.end();
  ap_active = false;
}

bool WebControl::queueCommand(const String& command, uint32_t seconds,
                              String& error, bool& radio_out) {
  String cmd = command;
  cmd.trim();
  if (cmd.length() == 0) { error = "Perintah kosong"; return false; }
  if (cmd.length() > kMaxCommandLength) {
    error = "Perintah terlalu panjang (maks 240 karakter)";
    return false;
  }
  if (seconds < 1 || seconds > 3600) {
    error = "Timer harus 1-3600 detik";
    return false;
  }
  String segments[4];
  if (splitSegments(cmd, segments, 4) == 0) {
    error = "Perintah kosong";
    return false;
  }
  const String tok = firstToken(cmd);
  if (cmd.indexOf("sethtmlstr") >= 0) {
    error = "sethtmlstr butuh serial; tidak bisa dari Web UI";
    return false;
  }
  if (tok == "update") {
    error = "Update firmware dari Web UI dinonaktifkan; flash lewat USB";
    return false;
  }
  // Fail before the AP disappears when a list attack has no selected input.
  // Marauder beacon-list only transmits ssids with selected=true; entries
  // added by the old UI were selected=false, so it silently sent nothing.
  if (cmd == "attack -t beacon -l" && selectedSsidCount() == 0) {
    error = "Belum ada SSID terpilih untuk beacon spam";
    return false;
  }
  if (cmd == "attack -t beacon -a" && selectedApCount() == 0) {
    error = "Belum ada AP terpilih untuk beacon spam";
    return false;
  }

  MutexGuard guard;
  if (state != STATE_IDLE) {
    error = "Masih ada perintah/tool yang berjalan";
    return false;
  }
  radio_out = commandNeedsRadio(cmd);
  pending_command = cmd;
  pending_seconds = seconds;
  pending_radio = radio_out;
  pending_reboot = (tok == "reboot");
  pending_execute_at = millis() + (radio_out ? 700 : 150);
  last_command = cmd;
  state = STATE_PENDING;
  oled_dirty = true;
  addEvent("Antre: " + cmd + " (" + String(seconds) + " detik" +
           (radio_out ? ", radio" : ", instan") + ")");
  return true;
}

void WebControl::executeInstant(const String& command, uint32_t seconds) {
  String segments[4];
  const int n = splitSegments(command, segments, 4);
  {
    MutexGuard guard(pdMS_TO_TICKS(2000));
    for (int i = 0; i < n; i++) {
      const String tok = firstToken(segments[i]);
      if (tok == "stopscan") {
        recon_obj.stop();
        wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
      } else if (tok == "channel") {
        const int idx = segments[i].indexOf("-s");
        if (idx >= 0) {
          int ch = segments[i].substring(idx + 2).toInt();
          if (ch < 1) ch = 1;
          if (ch > 13) ch = 13;
          wifi_scan_obj.set_channel = ch;
        }
      } else {
        cli_obj.runCommand(segments[i]);
      }
    }
  }
  if (wifi_scan_obj.currentScanMode == SHOW_INFO) {
    wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  }
  if (wifi_scan_obj.scanning() || recon_obj.active()) {
    addEvent("Perintah instan memulai tool radio; timer diberlakukan");
    detachControlApOnly();
    beacon_tx_ok_at_start = wifi_scan_obj.beacon_tx_ok_total;
    beacon_tx_fail_at_start = wifi_scan_obj.beacon_tx_fail_total;
    running_command = command;
    running_seconds = seconds;
    running_started_at = millis();
    running_deadline = running_started_at + seconds * 1000UL;
    not_scanning_since = 0;
    active_ap_scan = false;
    state = STATE_RUNNING;
    last_result = "Tool berjalan " + String(seconds) + " detik: " + command;
    oled_dirty = true;
    return;
  }
  state = STATE_IDLE;
  last_result = "Perintah instan selesai: " + command;
  addEvent(last_result);
  normalizeIdleRadioFlags();
  oled_dirty = true;
}

void WebControl::sortAccessPointsByRssi() {
  if (!access_points) return;
  const int n = access_points->size();
  for (int i = 0; i < n; i++) {
    for (int j = i + 1; j < n; j++) {
      if (access_points->get(j).rssi > access_points->get(i).rssi) {
        AccessPoint a = access_points->get(i);
        AccessPoint b = access_points->get(j);
        access_points->set(i, b);
        access_points->set(j, a);
      }
    }
  }
}

void WebControl::startActiveApScan(uint32_t seconds) {
  stopAPForTool(false);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  delay(120);
  WiFi.scanDelete();
  active_ap_scan = true;
  active_scan_in_progress = false;
  active_scan_consecutive_failures = 0;
  active_scan_rounds = 0;
  active_scan_next_at = millis();
  last_active_scan_count = access_points ? access_points->size() : 0;
  running_command = "webscanap";
  running_seconds = seconds;
  running_started_at = millis();
  running_deadline = running_started_at + seconds * 1000UL;
  not_scanning_since = 0;
  state = STATE_RUNNING;
  last_result = "Scan AP aktif berjalan " + String(seconds) +
                " detik (berulang sampai timer habis)";
  const int started = WiFi.scanNetworks(true, true);
  active_scan_in_progress = started == WIFI_SCAN_RUNNING;
  if (!active_scan_in_progress) {
    active_scan_consecutive_failures = 1;
    active_scan_next_at = millis() + 700;
  }
  addEvent("Scan AP aktif dimulai " + String(seconds) +
           " detik, putaran berulang, heap=" + String(ESP.getFreeHeap()) +
           " start=" + String(started));
  oled_dirty = true;
}

bool WebControl::mergeAccessPointsFromActiveScan(int found) {
  if (!access_points || found < 0) return false;

  // Merge into the existing list instead of clearing it every round:
  // selection, station links and packets survive, RSSI/channel/security
  // are refreshed, and APs seen in any round stay in the final list.
  int order[128];
  const int total = min(found, 128);
  for (int i = 0; i < total; i++) order[i] = i;
  for (int i = 0; i < total; i++) {
    for (int j = i + 1; j < total; j++) {
      if (WiFi.RSSI(order[j]) > WiFi.RSSI(order[i])) {
        const int t = order[i]; order[i] = order[j]; order[j] = t;
      }
    }
  }

  int added = 0;
  int updated = 0;
  for (int oi = 0; oi < total; oi++) {
    const int i = order[oi];
    const uint8_t* bssid = WiFi.BSSID(i);
    if (!bssid) continue;
    int existing = -1;
    for (int j = 0; j < access_points->size(); j++) {
      if (macEqual(access_points->get(j).bssid, bssid)) { existing = j; break; }
    }
    if (existing >= 0) {
      AccessPoint ap = access_points->get(existing);
      const String essid = WiFi.SSID(i);
      if (essid.length() > 0) ap.essid = essid;
      ap.channel = (uint8_t)WiFi.channel(i);
      ap.rssi = (int8_t)WiFi.RSSI(i);
      ap.sec = mapSecurity(WiFi.encryptionType(i));
      ap.last_seen_ms = millis();
      access_points->set(existing, ap);
      updated++;
      continue;
    }
    if (access_points->size() >= kMaxApList) continue;
    if (ESP.getFreeHeap() < 26000) {
      addEvent("Scan AP berhenti menambah: heap rendah " + String(ESP.getFreeHeap()));
      break;
    }
    AccessPoint ap;
    ap.essid = WiFi.SSID(i);
    if (ap.essid.length() == 0) ap.essid = webMacToString(bssid);  // hidden
    ap.channel = (uint8_t)WiFi.channel(i);
    memcpy(ap.bssid, bssid, 6);
    ap.selected = false;
    ap.attack_scope = 0;
    ap.beacon[0] = 0;
    ap.beacon[1] = 0;
    ap.rssi = (int8_t)WiFi.RSSI(i);
    ap.stations = new LinkedList<uint16_t>();
    ap.packets = 0;
    ap.sec = mapSecurity(WiFi.encryptionType(i));
    ap.wps = false;
    ap.man = "";
    ap.has_msg_1 = ap.has_msg_2 = ap.has_msg_3 = ap.has_msg_4 = false;
    ap.last_seen_ms = millis();
    if (access_points->add(ap)) added++;
    else delete ap.stations;
  }
  sortAccessPointsByRssi();
  last_active_scan_count = access_points->size();
  addEvent("Scan AP putaran " + String(active_scan_rounds + 1) +
           ": ditemukan=" + String(found) + " baru=" + String(added) +
           " update=" + String(updated) +
           " total daftar=" + String(last_active_scan_count) +
           " heap=" + String(ESP.getFreeHeap()));
  return true;
}

void WebControl::finishActiveApScanAtDeadline(uint32_t currentTime) {
  // Deadline reached: merge a just-finished round if there is one, then
  // hand over to stopTool() which restores the control AP.
  if (active_scan_in_progress) {
    const int result = WiFi.scanComplete();
    if (result >= 0) {
      mergeAccessPointsFromActiveScan(result);
      active_scan_rounds++;
    }
  }
  WiFi.scanDelete();
  active_scan_in_progress = false;
  active_ap_scan = false;
  finish_result_override =
      "Scan AP selesai " + String(running_seconds) + " detik, " +
      String(active_scan_rounds) + " putaran: " +
      String(access_points ? access_points->size() : 0) +
      " AP di daftar. Tap AP untuk memilih.";
  addEvent(finish_result_override + " elapsed=" +
           String((currentTime - running_started_at) / 1000) + " detik");
}

void WebControl::pollActiveApScan(uint32_t currentTime) {
  if (!active_ap_scan || state != STATE_RUNNING) return;
  const int32_t remaining_ms = (int32_t)(running_deadline - currentTime);
  if (remaining_ms <= 0) return;  // main() deadline path finishes the scan

  if (!active_scan_in_progress) {
    // Between rounds. Start another round only if it can plausibly finish
    // before the deadline; otherwise wait out the remaining timer with the
    // control AP still off, exactly as the user selected.
    if ((int32_t)(currentTime - active_scan_next_at) < 0) return;
    if (remaining_ms < 1500) return;
    WiFi.scanDelete();
    const int started = WiFi.scanNetworks(true, true);
    active_scan_in_progress = started == WIFI_SCAN_RUNNING;
    if (!active_scan_in_progress) {
      active_scan_consecutive_failures++;
      active_scan_next_at = currentTime + 700;
      addEvent("Scan AP gagal mulai (kode " + String(started) + "), gagal beruntun=" +
               String(active_scan_consecutive_failures));
    }
    return;
  }

  const int result = WiFi.scanComplete();
  if (result == WIFI_SCAN_RUNNING) return;
  active_scan_in_progress = false;
  if (result >= 0) {
    mergeAccessPointsFromActiveScan(result);
    active_scan_rounds++;
    active_scan_consecutive_failures = 0;
    WiFi.scanDelete();
    // Do NOT stop here: one active scan only takes ~2 s, but the user
    // picked the duration. Keep scanning/merging until the deadline.
    active_scan_next_at = currentTime + 250;
    oled_dirty = true;
    return;
  }

  // Scan failed: retry inside the selected duration. Only give up early
  // after repeated total failure, never after a single failed round.
  active_scan_consecutive_failures++;
  WiFi.scanDelete();
  addEvent("Scan AP putaran gagal (kode " + String(result) +
           "), gagal beruntun=" + String(active_scan_consecutive_failures) +
           " sisa=" + String(remaining_ms / 1000) + " detik");
  if (active_scan_consecutive_failures >= 5 && active_scan_rounds == 0) {
    active_ap_scan = false;
    finish_result_override =
        "Scan AP aktif gagal berulang (kode " + String(result) +
        "). Coba lagi, atau pakai Scan AP + station.";
    addEvent(finish_result_override);
    stopTool("scan AP gagal berulang");
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  active_scan_next_at = currentTime + 700;
}

void WebControl::startRadioCommand(const String& command, uint32_t seconds) {
  if (firstToken(command) == "webscanap") {
    startActiveApScan(seconds);
    return;
  }
  active_ap_scan = false;
  active_scan_in_progress = false;
  beacon_tx_ok_at_start = wifi_scan_obj.beacon_tx_ok_total;
  beacon_tx_fail_at_start = wifi_scan_obj.beacon_tx_fail_total;
  stopAPForTool(true);
  String segments[4];
  const int n = splitSegments(command, segments, 4);
  for (int i = 0; i < n; i++) {
    addEvent("Menjalankan: " + segments[i] +
             " heap=" + String(ESP.getFreeHeap()));
    cli_obj.runCommand(segments[i]);
    if (wifi_scan_obj.currentScanMode == SHOW_INFO) {
      wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
    }
  }
  running_command = command;
  running_seconds = seconds;
  running_started_at = millis();
  running_deadline = running_started_at + seconds * 1000UL;
  not_scanning_since = 0;
  state = STATE_RUNNING;
  last_result = "Tool berjalan " + String(seconds) + " detik: " + command;
  addEvent(last_result + " mode=" + String(wifi_scan_obj.currentScanMode) +
           " ch=" + String(wifi_scan_obj.set_channel) +
           " ssidTerpilih=" + String(selectedSsidCount()) +
           " apTerpilih=" + String(selectedApCount()) +
           " wifiInit=" + String(esp_err_to_name(wifi_scan_obj.last_wifi_init_err)) +
           " wifiStart=" + String(esp_err_to_name(wifi_scan_obj.last_wifi_start_err)) +
           " apNetif=" + String(wifi_scan_obj.last_ap_netif_ready ? "ada" : "tidak"));
  oled_dirty = true;
}

void WebControl::stopTool(const char* reason) {
  if (active_ap_scan && active_scan_in_progress) {
    const int result = WiFi.scanComplete();
    if (result >= 0) {
      mergeAccessPointsFromActiveScan(result);
      active_scan_rounds++;
    }
    active_scan_in_progress = false;
  }
  addEvent(String("Menghentikan tool (") + reason + "): " + running_command +
           " mode=" + String(wifi_scan_obj.currentScanMode) +
           " ch=" + String(wifi_scan_obj.set_channel) +
           " AP=" + String(access_points ? access_points->size() : 0) +
           " STA=" + String(stations ? stations->size() : 0) +
           " ssidTerpilih=" + String(selectedSsidCount()) +
           " beaconTxOk=" +
           String(wifi_scan_obj.beacon_tx_ok_total - beacon_tx_ok_at_start) +
           " beaconTxGagal=" +
           String(wifi_scan_obj.beacon_tx_fail_total - beacon_tx_fail_at_start) +
           " txErrTerakhir=" +
           String(esp_err_to_name(wifi_scan_obj.last_beacon_tx_err)) +
           " heap=" + String(ESP.getFreeHeap()));
  if (!active_ap_scan) {
    cli_obj.runCommand("stopscan");
  }
  recon_obj.stop();
  wifi_scan_obj.shutdownBLE();
  WiFi.scanDelete();
  WiFi.disconnect(true);
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(300);
  wifi_scan_obj.wifi_connected = false;
  wifi_scan_obj.wifi_initialized = false;
  wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  active_ap_scan = false;
  active_scan_in_progress = false;
  state = STATE_IDLE;
  if (finish_result_override.length()) {
    last_result = finish_result_override;
    finish_result_override = "";
  } else {
    last_result = "Tool selesai (" + String(reason) + "): " + running_command;
  }
  running_command = "";
  if (startAP()) {
    server.begin();
    addEvent("AP kontrol kembali aktif");
  }
  oled_dirty = true;
}

void WebControl::executePending(uint32_t currentTime) {
  if (state != STATE_PENDING) return;
  if ((int32_t)(currentTime - pending_execute_at) < 0) return;
  const String command = pending_command;
  const uint32_t seconds = pending_seconds;
  const bool radio = pending_radio;
  const bool reboot = pending_reboot;
  pending_command = "";
  if (reboot) {
    addEvent("Reboot dari Web UI/OLED");
    delay(200);
    ESP.restart();
  }
  if (radio) {
    startRadioCommand(command, seconds);
  } else {
    executeInstant(command, seconds);
  }
}

String WebControl::stateJson() {
  MutexGuard guard(pdMS_TO_TICKS(2000));
  DynamicJsonDocument doc(32768);
  doc["version"] = MARAUDER_VERSION;
  doc["hardware"] = HARDWARE_NAME;
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  doc["variant"] = "OLED + joystick";
#else
  doc["variant"] = "Web biasa";
#endif
  doc["state"] = state == STATE_IDLE ? "idle"
                 : state == STATE_PENDING ? "pending" : "running";
  doc["scanMode"] = wifi_scan_obj.currentScanMode;
  doc["scanning"] = wifi_scan_obj.scanning() || active_ap_scan;
  doc["recon"] = recon_obj.active();
  doc["apActive"] = ap_active;
  doc["channel"] = wifi_scan_obj.set_channel;
  doc["freeHeap"] = ESP.getFreeHeap();
  doc["uptimeSec"] = millis() / 1000;
  doc["lastCommand"] = last_command;
  doc["lastResult"] = last_result;
  doc["remainingSec"] = state == STATE_RUNNING
      ? (int32_t)(running_deadline - millis()) / 1000 : 0;

  JsonObject counts = doc.createNestedObject("counts");
  counts["aps"] = access_points ? access_points->size() : 0;
  counts["stations"] = stations ? stations->size() : 0;
  counts["ble"] = ble_devices ? ble_devices->size() : 0;
  counts["ssids"] = ssids ? ssids->size() : 0;
  JsonObject selected = doc.createNestedObject("selected");
  selected["aps"] = selectedApCount();
  selected["ssids"] = selectedSsidCount();

  JsonArray aps = doc.createNestedArray("aps");
  if (access_points) {
    const int cap = min(access_points->size(), kMaxApList);
    for (int i = 0; i < cap; i++) {
      const AccessPoint& ap = access_points->get(i);
      JsonObject o = aps.createNestedObject();
      o["i"] = i; o["ssid"] = ap.essid; o["bssid"] = webMacToString(ap.bssid);
      o["ch"] = ap.channel; o["rssi"] = ap.rssi; o["sel"] = ap.selected;
      o["sta"] = ap.stations ? ap.stations->size() : 0;
      o["packets"] = ap.packets; o["sec"] = ap.sec;
    }
  }
  JsonArray stas = doc.createNestedArray("stations");
  if (stations) {
    const int cap = min(stations->size(), 60);
    for (int i = 0; i < cap; i++) {
      const Station& st = stations->get(i);
      JsonObject o = stas.createNestedObject();
      o["i"] = i; o["mac"] = webMacToString(st.mac); o["ap"] = st.ap;
      o["sel"] = st.selected; o["packets"] = st.packets;
    }
  }
  JsonArray ble = doc.createNestedArray("ble");
  if (ble_devices) {
    const int cap = min(ble_devices->size(), 40);
    for (int i = 0; i < cap; i++) {
      const BleDevice& b = ble_devices->get(i);
      JsonObject o = ble.createNestedObject();
      o["i"] = i; o["mac"] = webMacToString(b.mac); o["name"] = b.name;
      o["type"] = b.device_type; o["rssi"] = b.rssi; o["sel"] = b.selected;
    }
  }
  JsonArray ssid_arr = doc.createNestedArray("ssids");
  if (ssids) {
    const int cap = min(ssids->size(), kMaxSsidList);
    for (int i = 0; i < cap; i++) {
      const ssid& s = ssids->get(i);
      JsonObject o = ssid_arr.createNestedObject();
      o["i"] = i; o["ssid"] = s.essid; o["ch"] = s.channel;
      o["sel"] = s.selected;
    }
  }
  JsonArray tags = doc.createNestedArray("airtags");
  if (airtags) {
    const int cap = min(airtags->size(), 20);
    for (int i = 0; i < cap; i++) {
      JsonObject o = tags.createNestedObject();
      o["i"] = i; o["mac"] = airtags->get(i).mac;
      o["rssi"] = airtags->get(i).rssi;
    }
  }
  JsonArray flips = doc.createNestedArray("flippers");
  if (flippers) {
    const int cap = min(flippers->size(), 20);
    for (int i = 0; i < cap; i++) {
      JsonObject o = flips.createNestedObject();
      o["i"] = i; o["mac"] = flippers->get(i).mac;
      o["name"] = flippers->get(i).name; o["rssi"] = flippers->get(i).rssi;
    }
  }
  JsonArray probes = doc.createNestedArray("probes");
  if (probe_req_ssids) {
    const int cap = min(probe_req_ssids->size(), 40);
    for (int i = 0; i < cap; i++) {
      JsonObject o = probes.createNestedObject();
      o["i"] = i; o["ssid"] = probe_req_ssids->get(i).essid;
      o["requests"] = probe_req_ssids->get(i).requests;
    }
  }
  JsonArray ev = doc.createNestedArray("events");
  for (uint8_t i = 0; i < event_size; i++) {
    const uint8_t idx = (event_head + EVENT_COUNT - event_size + i) % EVENT_COUNT;
    ev.add(events[idx]);
  }
  String out;
  serializeJson(doc, out);
  return out;
}

void WebControl::registerRoutes() {
  if (routes_registered) return;
  routes_registered = true;

  server.on("/", HTTP_GET, [this](AsyncWebServerRequest* request) {
    if (wifi_scan_obj.currentScanMode == WIFI_SCAN_EVIL_PORTAL) {
      request->send(200, "text/html", index_html ? index_html : "");
      return;
    }
    AsyncWebServerResponse* response =
        request->beginResponse(200, "text/html", kIndexHtml);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  });

  server.on("/api/state", HTTP_GET, [this](AsyncWebServerRequest* request) {
    sendJson(request, 200, stateJson());
  });

  server.on("/api/run", HTTP_POST, [this](AsyncWebServerRequest* request) {
    String cmd;
    uint32_t seconds = 30;
    if (request->hasParam("cmd", true)) cmd = request->getParam("cmd", true)->value();
    if (request->hasParam("seconds", true)) {
      seconds = (uint32_t)request->getParam("seconds", true)->value().toInt();
    }
    String error;
    bool radio = false;
    if (!queueCommand(cmd, seconds, error, radio)) {
      sendJson(request, 400, jsonMessage(false, error));
      return;
    }
    sendJson(request, 200, jsonMessage(true, radio
        ? "Tool dimulai. Wi-Fi ajaib mati, lalu hidup lagi otomatis."
        : "Perintah instan dijalankan; AP tetap aktif."));
  });

  server.on("/api/select", HTTP_POST, [this](AsyncWebServerRequest* request) {
    if (state != STATE_IDLE) {
      sendJson(request, 409, jsonMessage(false, "Tool sedang berjalan"));
      return;
    }
    const String type = request->hasParam("type", true)
        ? request->getParam("type", true)->value() : "";
    const String action = request->hasParam("action", true)
        ? request->getParam("action", true)->value() : "";
    const int index = request->hasParam("index", true)
        ? request->getParam("index", true)->value().toInt() : -1;
    const bool has_value = request->hasParam("value", true);
    const bool value = has_value &&
        request->getParam("value", true)->value().toInt() != 0;
    MutexGuard guard;
    bool ok = false;
    int changed = 0;
    auto apply_all = [&](auto* list) {
      if (!list) return;
      for (int i = 0; i < list->size(); i++) {
        auto item = list->get(i);
        const bool want = action == "all";
        if (item.selected != want) { item.selected = want; list->set(i, item); changed++; }
      }
      ok = true;
    };
    if (action == "all" || action == "none") {
      if (type == "ap") apply_all(access_points);
      else if (type == "sta") apply_all(stations);
      else if (type == "ble") apply_all(ble_devices);
      else if (type == "ssid") apply_all(ssids);
    } else if (type == "ap" && access_points && index >= 0 && index < access_points->size()) {
      AccessPoint ap = access_points->get(index);
      ap.selected = has_value ? value : !ap.selected;
      access_points->set(index, ap); ok = true; changed = 1;
    } else if (type == "sta" && stations && index >= 0 && index < stations->size()) {
      Station st = stations->get(index);
      st.selected = has_value ? value : !st.selected;
      stations->set(index, st); ok = true; changed = 1;
    } else if (type == "ble" && ble_devices && index >= 0 && index < ble_devices->size()) {
      BleDevice b = ble_devices->get(index);
      b.selected = has_value ? value : !b.selected;
      ble_devices->set(index, b); ok = true; changed = 1;
    } else if (type == "ssid" && ssids && index >= 0 && index < ssids->size()) {
      ssid s = ssids->get(index);
      s.selected = has_value ? value : !s.selected;
      ssids->set(index, s); ok = true; changed = 1;
    }
    if (ok) {
      addEvent("Pilih " + type + " " +
               (action.length() ? action : ("#" + String(index) + "=" + String(value ? 1 : 0))) +
               " berubah=" + String(changed));
      oled_dirty = true;
    }
    sendJson(request, ok ? 200 : 400,
             jsonMessage(ok, ok ? "Pilihan diubah" : "Index/type tidak valid"));
  });

  server.on("/api/ssid", HTTP_POST, [this](AsyncWebServerRequest* request) {
    if (state != STATE_IDLE) {
      sendJson(request, 409, jsonMessage(false, "Tool sedang berjalan"));
      return;
    }
    String mode = request->hasParam("mode", true)
        ? request->getParam("mode", true)->value() : "add";
    String name = request->hasParam("name", true)
        ? request->getParam("name", true)->value() : "";
    int count = request->hasParam("count", true)
        ? request->getParam("count", true)->value().toInt() : 1;
    name.trim();
    // Strip control characters; keep normal spaces/UTF-8 in the SSID.
    String clean;
    for (size_t i = 0; i < name.length(); i++) {
      const uint8_t c = (uint8_t)name.charAt(i);
      if (c >= 0x20 && c != 0x7F) clean += name.charAt(i);
    }
    name = clean;
    name.trim();

    MutexGuard guard;
    int added = 0, existing = 0;
    if (mode == "manual-generate") {
      if (name.length() == 0) {
        sendJson(request, 400, jsonMessage(false, "Nama SSID manual kosong"));
        return;
      }
      count = constrain(count, 1, 50);
      for (int i = 0; i < count; i++) {
        const String suffix = i == 0 ? "" : " " + String(i);
        const String base = truncateUtf8Bytes(name, 32 - suffix.length());
        if (base.length() == 0) break;
        bool existed = false;
        if (addSsidEntry(base + suffix, true, existed)) {
          if (existed) existing++; else added++;
        } else {
          break;  // list full
        }
      }
    } else if (mode == "random") {
      count = constrain(count, 1, 50);
      static const char* chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
      for (int i = 0; i < count; i++) {
        String essid;
        for (int j = 0; j < 6; j++) essid += chars[random(62)];
        bool existed = false;
        if (addSsidEntry(essid, true, existed)) {
          if (existed) existing++; else added++;
        } else break;
      }
    } else {  // add one manual SSID, auto-selected for beacon spam
      if (name.length() == 0 || name.length() > 32) {
        sendJson(request, 400, jsonMessage(false, "Nama SSID harus 1-32 byte"));
        return;
      }
      bool existed = false;
      if (addSsidEntry(name, true, existed)) {
        if (existed) existing++; else added++;
      }
    }
    const bool ok = added + existing > 0;
    if (ok) {
      addEvent("SSID " + mode + ": tambah=" + String(added) +
               " sudah ada=" + String(existing) +
               " terpilih=" + String(selectedSsidCount()));
      oled_dirty = true;
    }
    DynamicJsonDocument doc(768);
    doc["ok"] = ok;
    doc["added"] = added;
    doc["existing"] = existing;
    doc["selected"] = selectedSsidCount();
    doc["message"] = ok
        ? ("SSID siap: " + String(added) + " baru, " + String(existing) +
           " sudah ada, " + String(selectedSsidCount()) + " terpilih")
        : "Gagal menambah SSID (daftar penuh?)";
    String out;
    serializeJson(doc, out);
    sendJson(request, ok ? 200 : 500, out);
  });

  server.on("/api/channel", HTTP_POST, [this](AsyncWebServerRequest* request) {
    int ch = request->hasParam("value", true)
        ? request->getParam("value", true)->value().toInt() : 0;
    if (ch < 1 || ch > 13) {
      sendJson(request, 400, jsonMessage(false, "Channel harus 1-13"));
      return;
    }
    wifi_scan_obj.set_channel = ch;
    addEvent("Channel diatur ke " + String(ch));
    sendJson(request, 200, jsonMessage(true, "Channel = " + String(ch)));
  });

  server.on("/api/reboot", HTTP_POST, [this](AsyncWebServerRequest* request) {
    String error;
    bool radio = false;
    if (!queueCommand("reboot", 1, error, radio)) {
      sendJson(request, 409, jsonMessage(false, error));
      return;
    }
    sendJson(request, 200, jsonMessage(true, "Reboot… sambungkan ulang ke Wi-Fi ajaib"));
  });

  server.onNotFound([this](AsyncWebServerRequest* request) {
    if (wifi_scan_obj.currentScanMode == WIFI_SCAN_EVIL_PORTAL) {
      request->send(200, "text/html", index_html ? index_html : "");
      return;
    }
    request->redirect("/");
  });
}

void WebControl::updateLeds(uint32_t currentTime) {
  bool blue = false;
  if (state == STATE_RUNNING) {
    // Double blink: 120ms on, 120 off, 120 on, 650 off, repeat.
    const uint32_t phase = (currentTime - running_started_at) % 1010;
    blue = phase < 120 || (phase >= 240 && phase < 360);
  } else if (state == STATE_PENDING) {
    blue = (currentTime % 500) < 120;
  }
  digitalWrite(kLedPin, blue ? HIGH : LOW);
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  digitalWrite(kLedBluePin, blue ? HIGH : LOW);
  // Red = control AP ready while idle; off while a radio tool owns the air.
  digitalWrite(kLedRedPin,
               (state == STATE_IDLE && ap_active) ? HIGH : LOW);
#endif
}

void WebControl::setupLocalUi() {
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  pinMode(kJoySwPin, INPUT_PULLUP);
  pinMode(kLedRedPin, OUTPUT);
  pinMode(kLedBluePin, OUTPUT);
  digitalWrite(kLedRedPin, LOW);
  digitalWrite(kLedBluePin, LOW);
  // External LEDs are optional: driving GPIO26/27 with nothing connected is
  // harmless (no error/bootloop); the onboard GPIO2 LED remains primary.
  // Calibrate joystick centre only if both axes look stable and centred.
  // A missing joystick leaves GPIO34/35 floating, so unstable/extreme boot
  // readings keep axis navigation disabled until a stable centre appears.
  {
    long sum_x = 0, sum_y = 0;
    int min_x = 4095, max_x = 0, min_y = 4095, max_y = 0;
    for (int i = 0; i < 24; i++) {
      const int x = analogRead(kJoyVrxPin);
      const int y = analogRead(kJoyVryPin);
      sum_x += x; sum_y += y;
      min_x = min(min_x, x); max_x = max(max_x, x);
      min_y = min(min_y, y); max_y = max(max_y, y);
      delay(2);
    }
    const int avg_x = sum_x / 24;
    const int avg_y = sum_y / 24;
    joy_last_x = avg_x;
    joy_last_y = avg_y;
    if (max_x - min_x < 350 && max_y - min_y < 350 &&
        avg_x > 900 && avg_x < 3200 && avg_y > 900 && avg_y < 3200) {
      joy_center_x = avg_x;
      joy_center_y = avg_y;
      joy_enabled = true;
      Serial.printf("[WebControl] Joystick centre x=%d y=%d\n", avg_x, avg_y);
    } else {
      joy_enabled = false;
      Serial.println("[WebControl] Joystick tidak terdeteksi/stabil; axis nonaktif, Web UI tetap jalan");
    }
  }
  Wire.begin(kOledSdaPin, kOledSclPin);
  oled_ready = oled.begin(SSD1306_SWITCHCAPVCC, kOledAddress);
  if (oled_ready) {
    oled.clearDisplay();
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextSize(1);
    oled.setCursor(0, 0);
    oled.println("Marauder Web");
    oled.println("LeleXyz Edition");
    oled.println("");
    oled.println("AP: ajaib");
    oled.println("192.168.4.1");
    oled.display();
  } else {
    Serial.println("[WebControl] OLED SSD1306 tidak terdeteksi; Web UI tetap jalan");
  }
#else
  oled_ready = false;
#endif
  oled_dirty = true;
}

void WebControl::localUiDirection(int8_t dir) {
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  if (state == STATE_RUNNING) return;
  if (menu_page == 0) {
    constexpr int kItems = 7;
    if (dir == 1) menu_index = (menu_index + kItems - 1) % kItems;
    else if (dir == 2) menu_index = (menu_index + 1) % kItems;
  } else if (menu_page == 1) {
    const int n = access_points ? access_points->size() : 0;
    if (n > 0) {
      if (dir == 1) ap_cursor = (ap_cursor + n - 1) % n;
      else if (dir == 2) ap_cursor = (ap_cursor + 1) % n;
      else if (dir == 3) ap_cursor = max(0, ap_cursor - 5);
      else if (dir == 4) ap_cursor = min(n - 1, ap_cursor + 5);
    }
  } else if (menu_page == 3) {
    if (dir == 3) menu_page = 0;  // left = cancel reboot
  }
  oled_dirty = true;
#else
  (void)dir;
#endif
}

void WebControl::localUiClick() {
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  if (state == STATE_RUNNING) return;
  String error;
  bool radio = false;
  if (menu_page == 1) {
    if (access_points && ap_cursor >= 0 && ap_cursor < access_points->size()) {
      AccessPoint ap = access_points->get(ap_cursor);
      ap.selected = !ap.selected;
      access_points->set(ap_cursor, ap);
      addEvent("OLED toggle AP #" + String(ap_cursor));
    }
    oled_dirty = true;
    return;
  }
  if (menu_page == 2) { menu_page = 0; oled_dirty = true; return; }
  if (menu_page == 3) {
    queueCommand("reboot", 1, error, radio);
    return;
  }
  switch (menu_index) {
    case 0: queueCommand("webscanap", 30, error, radio); break;
    case 1: menu_page = 1; ap_cursor = 0; break;
    case 2:
      if (!queueCommand("attack -t beacon -l", 20, error, radio)) {
        last_result = error;
        addEvent("OLED beacon gagal: " + error);
      }
      break;
    case 3: queueCommand("sniffbt", 30, error, radio); break;
    case 4: queueCommand("scanall", 30, error, radio); break;
    case 5: menu_page = 2; break;
    case 6: menu_page = 3; break;
  }
  oled_dirty = true;
#endif
}

void WebControl::localUiLongPress() {
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  if (state == STATE_RUNNING) {
    stopTool("joystick tahan");
    return;
  }
  menu_page = 0;
  oled_dirty = true;
#endif
}

void WebControl::drawLocalUi(uint32_t currentTime, bool force) {
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  if (!oled_ready) return;
  if (!force && !oled_dirty && currentTime - last_oled_draw < 500) return;
  if (!force && state != STATE_RUNNING && !oled_dirty &&
      currentTime - last_oled_draw < 1000) return;
  last_oled_draw = currentTime;
  oled_dirty = false;

  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setCursor(0, 0);

  if (state == STATE_RUNNING) {
    const int32_t remain = (int32_t)(running_deadline - currentTime) / 1000;
    oled.println("TOOL JALAN");
    oled.println(truncUi(running_command, 21));
    oled.println("");
    oled.print("Sisa: ");
    oled.print(remain > 0 ? remain : 0);
    oled.println(" dtk");
    oled.print("AP:");
    oled.print(access_points ? access_points->size() : 0);
    oled.print(" SSID:");
    oled.print(selectedSsidCount());
    oled.println("");
    oled.println("AP ajaib mati");
    oled.println("Tahan klik/BOOT=stop");
    oled.display();
    return;
  }

  if (menu_page == 1) {
    const int n = access_points ? access_points->size() : 0;
    oled.print("DAFTAR AP ");
    oled.print(n);
    oled.print(" (");
    oled.print(selectedApCount());
    oled.println(" pil)");
    if (n == 0) {
      oled.println("");
      oled.println("Kosong.");
      oled.println("Scan AP dulu.");
    } else {
      ap_cursor = constrain(ap_cursor, 0, n - 1);
      int start = ap_cursor - 2;
      if (start < 0) start = 0;
      if (start > max(0, n - 5)) start = max(0, n - 5);
      for (int row = 0; row < 5 && start + row < n; row++) {
        const int i = start + row;
        const AccessPoint& ap = access_points->get(i);
        oled.print(i == ap_cursor ? ">" : " ");
        oled.print(ap.selected ? "[x]" : "[ ]");
        oled.print(truncUi(ap.essid, 12));
        oled.print(" ");
        oled.println(ap.rssi);
      }
    }
    oled.println("Klik=pilih tahan=back");
    oled.display();
    return;
  }

  if (menu_page == 2) {
    oled.println("INFO");
    oled.println("AP: ajaib");
    oled.println("IP: 192.168.4.1");
    oled.print("AP:");
    oled.print(access_points ? access_points->size() : 0);
    oled.print(" STA:");
    oled.println(stations ? stations->size() : 0);
    oled.print("SSID:");
    oled.print(ssids ? ssids->size() : 0);
    oled.print(" pil:");
    oled.println(selectedSsidCount());
    oled.print("Heap:");
    oled.print(ESP.getFreeHeap() / 1024);
    oled.println("KB");
    oled.println("Klik=back");
    oled.display();
    return;
  }

  if (menu_page == 3) {
    oled.println("REBOOT ESP32?");
    oled.println("");
    oled.println("Klik = ya reboot");
    oled.println("Kiri/tahan = batal");
    oled.display();
    return;
  }

  static const char* items[] = {
    "Scan AP", "Daftar AP", "Beacon SSID pil", "Sniff BLE",
    "Scan AP+station", "Info", "Reboot"
  };
  oled.print("MARAUDER ");
  oled.println(ap_active ? "ajaib" : "....");
  oled.print("AP:");
  oled.print(access_points ? access_points->size() : 0);
  oled.print(" SSIDpil:");
  oled.println(selectedSsidCount());
  int start = (int)menu_index - 2;
  if (start < 0) start = 0;
  if (start > 2) start = 2;
  for (int row = 0; row < 5; row++) {
    const int i = start + row;
    oled.print(i == menu_index ? "> " : "  ");
    oled.println(items[i]);
  }
  oled.display();
#else
  (void)currentTime;
  (void)force;
#endif
}

void WebControl::mainLocalUi(uint32_t currentTime) {
#ifdef MARAUDER_WEB_OLED_JOYSTICK
  // Same axis mapping as Profesor's example firmware:
  // VRX low=UP, VRX high=DOWN, VRY low=RIGHT, VRY high=LEFT.
  // Sample at 50 Hz. If the joystick is absent, GPIO34/35 float; axis input
  // stays disabled until both axes sit near a stable centre for 1 second,
  // and even then a direction must remain stable for 140 ms before acting.
  // SW uses INPUT_PULLUP, so a missing switch simply reads released and can
  // never click/run a tool by itself.
  if (currentTime - joy_last_sample >= 20) {
    joy_last_sample = currentTime;
    const int x = analogRead(kJoyVrxPin);
    const int y = analogRead(kJoyVryPin);

    if (!joy_enabled) {
      const bool centred = x > 1100 && x < 3000 && y > 1100 && y < 3000;
      const bool stable = abs(x - joy_last_x) < 180 && abs(y - joy_last_y) < 180;
      if (centred && stable) {
        if (joy_stable_since == 0) joy_stable_since = currentTime;
        if (currentTime - joy_stable_since >= 1000) {
          joy_center_x = x;
          joy_center_y = y;
          joy_enabled = true;
          joy_candidate_dir = 0;
          addEvent("Joystick terdeteksi, centre x=" + String(x) + " y=" + String(y));
        }
      } else {
        joy_stable_since = 0;
      }
      joy_last_x = x;
      joy_last_y = y;
    } else {
      const int dx = x - joy_center_x;
      const int dy = y - joy_center_y;
      int8_t dir = 0;
      int axis_value = 0;
      if (abs(dx) > 750 && abs(dx) >= abs(dy)) {
        dir = dx < 0 ? 1 : 2;
        axis_value = x;
      } else if (abs(dy) > 750) {
        dir = dy < 0 ? 4 : 3;
        axis_value = y;
      }

      if (dir != joy_candidate_dir) {
        joy_candidate_dir = dir;
        joy_candidate_since = currentTime;
        joy_candidate_min = axis_value;
        joy_candidate_max = axis_value;
        joy_candidate_triggered = false;
        joy_dir = dir;
      } else if (dir != 0) {
        joy_candidate_min = min(joy_candidate_min, axis_value);
        joy_candidate_max = max(joy_candidate_max, axis_value);
        if (joy_candidate_max - joy_candidate_min > 500) {
          // Floating/noisy axis: restart the stability window.
          joy_candidate_since = currentTime;
          joy_candidate_min = axis_value;
          joy_candidate_max = axis_value;
          joy_candidate_triggered = false;
        } else if (!joy_candidate_triggered &&
                   currentTime - joy_candidate_since >= 140) {
          joy_candidate_triggered = true;
          joy_next_repeat = currentTime + 450;
          localUiDirection(dir);
        } else if (joy_candidate_triggered &&
                   (int32_t)(currentTime - joy_next_repeat) >= 0) {
          joy_next_repeat = currentTime + 200;
          localUiDirection(dir);
        }
      }
      joy_last_x = x;
      joy_last_y = y;
    }
  }

  const bool sw = digitalRead(kJoySwPin) == LOW;
  if (sw && joy_sw_pressed_since == 0) {
    joy_sw_pressed_since = currentTime;
    joy_sw_latched = false;
  }
  if (sw && !joy_sw_latched &&
      currentTime - joy_sw_pressed_since >= 700) {
    joy_sw_latched = true;
    localUiLongPress();
  }
  if (!sw && joy_sw_pressed_since != 0) {
    const uint32_t held = currentTime - joy_sw_pressed_since;
    joy_sw_pressed_since = 0;
    if (!joy_sw_latched && held < 700) localUiClick();
    joy_sw_latched = false;
  }
  drawLocalUi(currentTime);
#else
  (void)currentTime;
#endif
}

void WebControl::setup() {
  if (!web_mutex) web_mutex = xSemaphoreCreateRecursiveMutex();
  pinMode(kBootPin, INPUT_PULLUP);
  pinMode(kLedPin, OUTPUT);
  digitalWrite(kLedPin, LOW);
  setupLocalUi();
  registerRoutes();
  if (startAP()) {
    server.begin();
  }
  addEvent("WebControl siap");
  drawLocalUi(millis(), true);
}

void WebControl::main(uint32_t currentTime) {
  executePending(currentTime);
  pollActiveApScan(currentTime);
  updateLeds(currentTime);
  mainLocalUi(currentTime);

  // BOOT button emergency stop while a tool is running.
  if (state == STATE_RUNNING) {
    if (digitalRead(kBootPin) == LOW) {
      if (boot_pressed_since == 0) boot_pressed_since = currentTime;
      if (!boot_stop_latched && currentTime - boot_pressed_since >= 800) {
        boot_stop_latched = true;
        stopTool("tombol BOOT");
        updateLeds(millis());
        drawLocalUi(millis(), true);
        return;
      }
    } else {
      boot_pressed_since = 0;
      boot_stop_latched = false;
    }
  } else {
    boot_pressed_since = 0;
    boot_stop_latched = false;
  }

  if (state == STATE_RUNNING) {
    if ((int32_t)(currentTime - running_deadline) >= 0) {
      if (active_ap_scan) finishActiveApScanAtDeadline(currentTime);
      stopTool("timer habis");
      return;
    }
    // The user-selected timer is the contract: a radio tool (beacon list,
    // beacon random, scans, attacks) stays in the running state with the
    // control AP off until the deadline, BOOT, or joystick long-press.
    // Never early-stop just because scanning()/recon momentarily reads
    // false; that made tools look unresponsive and restored "ajaib" early.
    not_scanning_since = 0;
    return;
  }

  if (state == STATE_IDLE) {
    normalizeIdleRadioFlags();
    if (currentTime - last_ap_check > 2000) {
      last_ap_check = currentTime;
      const bool ap_ok = WiFi.softAPIP() == kControlIp &&
                         WiFi.softAPSSID() == kControlSsid;
      if (!ap_ok) {
        addEvent("AP kontrol tidak aktif; menghidupkan ulang");
        server.end();
        if (startAP()) server.begin();
      } else {
        ap_active = true;
      }
      oled_dirty = true;
    }
  }
}

#endif // MARAUDER_WEB_CONTROL
