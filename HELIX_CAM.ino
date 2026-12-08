#include "esp_camera.h"
#include <WiFi.h>
#include <WiFiManager.h>
#include <WebServer.h>
#include "esp_http_server.h"
#include "lwip/sockets.h"

// ================ WIFI MANAGER ================
const char *PORTAL_NAME = "HELIX-CAM-SETUP";

// ================ CAMERA PIN (AI THINKER) ================
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27

#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5

#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22

#define FLASH_LED_PIN      4

WebServer controlServer(80);
httpd_handle_t streamServer = NULL;

bool cameraReady = false;
int flashState = 0;

// ================ AUTO-BITRATE ================
// Target ukuran tiap frame (KB). 0 = nonaktif (kehalusan manual dari dashboard).
// Frame yang lebih besar dari target -> kompresi dinaikkan, dan sebaliknya.
volatile int budgetKB = 25;
const int QUALITY_MIN = 4;    // paling halus
const int QUALITY_MAX = 45;   // paling kecil

static void adaptQuality(size_t len, float &avg, uint32_t &lastAdjust) {

  int budget = budgetKB;

  if (budget <= 0) {
    avg = 0;
    return;
  }

  avg = (avg <= 0) ? (float)len : (avg * 0.6f + (float)len * 0.4f);

  uint32_t now = millis();
  if (now - lastAdjust < 250) return;

  sensor_t *s = esp_camera_sensor_get();
  if (!s) return;

  int q = s->status.quality;
  int nq = q;
  float ratio = avg / (budget * 1024.0f);

  if (ratio > 1.5f) nq = q + 4;
  else if (ratio > 1.15f) nq = q + 2;
  else if (ratio < 0.7f) nq = q - 1;

  if (nq < QUALITY_MIN) nq = QUALITY_MIN;
  if (nq > QUALITY_MAX) nq = QUALITY_MAX;

  if (nq != q) {
    s->set_quality(s, nq);
    lastAdjust = now;
    avg = 0;  // ukur ulang setelah kualitas berubah
  }
}

// ================ NOMOR RESOLUSI DASHBOARD -> LIBRARY KAMERA ================
static bool mapFramesize(int id, framesize_t *out) {
  switch (id) {
    case 0:  *out = FRAMESIZE_96X96;   break;  // 96x96
    case 1:  *out = FRAMESIZE_QQVGA;   break;  // 160x120
    case 2:  *out = FRAMESIZE_QCIF;    break;  // 176x144
    case 3:  *out = FRAMESIZE_HQVGA;   break;  // 240x176
    case 4:  *out = FRAMESIZE_240X240; break;  // 240x240
    case 5:  *out = FRAMESIZE_QVGA;    break;  // 320x240
    case 6:  *out = FRAMESIZE_CIF;     break;  // 400x296
    case 7:  *out = FRAMESIZE_HVGA;    break;  // 480x320
    case 8:  *out = FRAMESIZE_VGA;     break;  // 640x480
    case 9:  *out = FRAMESIZE_SVGA;    break;  // 800x600
    case 10: *out = FRAMESIZE_XGA;     break;  // 1024x768
    case 11: *out = FRAMESIZE_HD;      break;  // 1280x720  (16:9)
    case 12: *out = FRAMESIZE_SXGA;    break;  // 1280x1024
    case 13: *out = FRAMESIZE_UXGA;    break;  // 1600x1200
    case 14: *out = FRAMESIZE_FHD;     break;  // 1920x1080 (16:9)
    default: return false;
  }
  return true;
}

// ================ STREAM HANDLER ================
static esp_err_t streamHandler(httpd_req_t *req) {

  esp_err_t result = httpd_resp_set_type(
    req, "multipart/x-mixed-replace;boundary=camframe"
  );

  if (result != ESP_OK) return result;

  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");

  // Kirim paket kecil (header frame) langsung tanpa menunggu
  int sock = httpd_req_to_sockfd(req);
  int one = 1;
  setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

  char header[128];

  float avgLen = 0;
  uint32_t lastAdjust = 0;
  uint32_t statStart = millis();
  uint32_t statFrames = 0;
  size_t statBytes = 0;

  while (true) {

    camera_fb_t *fb = esp_camera_fb_get();

    if (!fb) {
      result = ESP_FAIL;
      break;
    }

    if (fb->format != PIXFORMAT_JPEG) {
      esp_camera_fb_return(fb);
      result = ESP_FAIL;
      break;
    }

    size_t len = fb->len;

    // Pembatas + header dikirim sekaligus (lebih sedikit paket = lebih lancar)
    int headerLen = snprintf(
      header,
      sizeof(header),
      "\r\n--camframe\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
      (unsigned int)len
    );

    result = httpd_resp_send_chunk(req, header, headerLen);

    if (result == ESP_OK) {
      result = httpd_resp_send_chunk(
        req,
        (const char *)fb->buf,
        len
      );
    }

    esp_camera_fb_return(fb);

    if (result != ESP_OK) {
      break;  // klien putus, server bebas untuk koneksi berikutnya
    }

    adaptQuality(len, avgLen, lastAdjust);

    // Laporan ke Serial Monitor tiap 5 detik
    statFrames++;
    statBytes += len;
    uint32_t now = millis();

    if (now - statStart >= 5000) {

      sensor_t *s = esp_camera_sensor_get();

      Serial.printf(
        "Stream: %.1f fps, rata-rata %u KB/frame, kehalusan q=%d, target %d KB\n",
        statFrames * 1000.0f / (now - statStart),
        (unsigned)(statBytes / statFrames / 1024),
        s ? (int)s->status.quality : -1,
        (int)budgetKB
      );

      statStart = now;
      statFrames = 0;
      statBytes = 0;
    }
  }

  return result;
}

// ================ START STREAM SERVER ================
void startStreamServer() {

  httpd_config_t config = HTTPD_DEFAULT_CONFIG();

  config.server_port = 81;
  config.ctrl_port = 32769;
  config.max_uri_handlers = 4;
  config.lru_purge_enable = true;

  httpd_uri_t streamUri = {};

  streamUri.uri = "/stream";
  streamUri.method = HTTP_GET;
  streamUri.handler = streamHandler;
  streamUri.user_ctx = NULL;

  if (httpd_start(&streamServer, &config) == ESP_OK) {

    httpd_register_uri_handler(streamServer, &streamUri);

    Serial.println("Stream server started");

  } else {

    Serial.println("Stream server failed");
  }
}

// ================ CORS ================
void addCorsHeaders() {

  controlServer.sendHeader("Access-Control-Allow-Origin", "*");
  controlServer.sendHeader("Access-Control-Allow-Methods", "GET, OPTIONS");
  controlServer.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  controlServer.sendHeader("Cache-Control", "no-store");
}

// ================ FLASH (ON 100% / OFF 0%) ================
void setFlash(bool on) {

  flashState = on ? 1 : 0;
  digitalWrite(FLASH_LED_PIN, on ? HIGH : LOW);
}

// ================ HANDLER PORT 80 ================
void handleRoot() {

  addCorsHeaders();
  controlServer.send(200, "text/plain", "HELIX_CAM ESP32-CAM online");
}

void handleStatus() {

  char json[160];
  sensor_t *s = esp_camera_sensor_get();

  snprintf(
    json,
    sizeof(json),
    "{\"ok\":%d,\"flash\":%d,\"ip\":\"%s\",\"q\":%d,\"budget\":%d}",
    cameraReady ? 1 : 0,
    flashState,
    WiFi.localIP().toString().c_str(),
    s ? (int)s->status.quality : -1,
    (int)budgetKB
  );

  addCorsHeaders();
  controlServer.send(200, "application/json", json);
}

void handleControl() {

  addCorsHeaders();

  if (!controlServer.hasArg("var") || !controlServer.hasArg("val")) {
    controlServer.send(400, "application/json", "{\"success\":false}");
    return;
  }

  String name = controlServer.arg("var");
  int value = controlServer.arg("val").toInt();
  bool ok = false;

  if (name == "flash") {

    setFlash(value > 0);  // nilai berapa pun di atas 0 = menyala penuh
    ok = true;

  } else if (name == "budget") {

    if (value >= 0 && value <= 300) {
      budgetKB = value;   // 0 = auto-bitrate mati
      ok = true;
    }

  } else {

    sensor_t *s = esp_camera_sensor_get();

    if (s) {

      if (name == "framesize") {

        framesize_t fs;
        if (mapFramesize(value, &fs)) ok = (s->set_framesize(s, fs) == 0);

      } else if (name == "quality" && value >= 4 && value <= 63) {

        ok = (s->set_quality(s, value) == 0);

      } else if (name == "brightness" && value >= -2 && value <= 2) {

        ok = (s->set_brightness(s, value) == 0);

      } else if (name == "contrast" && value >= -2 && value <= 2) {

        ok = (s->set_contrast(s, value) == 0);

      } else if (name == "saturation" && value >= -2 && value <= 2) {

        ok = (s->set_saturation(s, value) == 0);

      } else if (name == "vflip" && (value == 0 || value == 1)) {

        ok = (s->set_vflip(s, value) == 0);

      } else if (name == "hmirror" && (value == 0 || value == 1)) {

        ok = (s->set_hmirror(s, value) == 0);
      }
    }
  }

  controlServer.send(
    ok ? 200 : 400,
    "application/json",
    ok ? "{\"success\":true}" : "{\"success\":false}"
  );
}

void handleFlash() {

  addCorsHeaders();

  String state = controlServer.arg("state");

  if (state == "on") {

    setFlash(true);
    controlServer.send(200, "text/plain", "ON");

  } else if (state == "off") {

    setFlash(false);
    controlServer.send(200, "text/plain", "OFF");

  } else {

    controlServer.send(400, "text/plain", "Use state=on or state=off");
  }
}

void handleCapture() {

  camera_fb_t *fb = esp_camera_fb_get();

  if (!fb) {
    controlServer.send(500, "text/plain", "Capture failed");
    return;
  }

  addCorsHeaders();
  controlServer.setContentLength(fb->len);
  controlServer.send(200, "image/jpeg", "");
  controlServer.client().write((const uint8_t *)fb->buf, fb->len);

  esp_camera_fb_return(fb);
}

// Hapus hotspot tersimpan, lalu kamera restart dan membuka portal pengaturan Wi-Fi.
// Buka dari browser: http://IP-KAMERA/wifi-reset?ok=1
void handleWifiReset() {

  addCorsHeaders();

  if (controlServer.arg("ok") != "1") {
    controlServer.send(200, "text/plain", "Untuk menghapus Wi-Fi tersimpan buka: /wifi-reset?ok=1");
    return;
  }

  controlServer.send(
    200,
    "text/plain",
    "Wi-Fi dihapus. Kamera restart, lalu sambungkan HP ke Wi-Fi HELIX-CAM-SETUP."
  );

  delay(800);

  WiFiManager wm;
  wm.resetSettings();

  delay(200);
  ESP.restart();
}

void handleOptions() {

  addCorsHeaders();
  controlServer.send(204);
}

// ================ SETUP ================
void setup() {

  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("HELIX_CAM OV5640");

  pinMode(FLASH_LED_PIN, OUTPUT);
  digitalWrite(FLASH_LED_PIN, LOW);

  // -------- CAMERA CONFIG --------
  camera_config_t config = {};

  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;

  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;

  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;

  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;

  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;

  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;

  // -------- BUFFER --------
  // Ukuran buffer ditentukan saat kamera dinyalakan. Dimulai dari UXGA supaya
  // resolusi tinggi di dashboard tidak terpotong, lalu diturunkan ke VGA setelah init.
  bool hasPSRAM = psramFound();

  if (hasPSRAM) {
    config.frame_size = FRAMESIZE_UXGA;
    config.jpeg_quality = 10;
    config.fb_count = 2;
    config.grab_mode = CAMERA_GRAB_LATEST;
    config.fb_location = CAMERA_FB_IN_PSRAM;
  } else {
    config.frame_size = FRAMESIZE_VGA;
    config.jpeg_quality = 12;
    config.fb_count = 1;
    config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
    config.fb_location = CAMERA_FB_IN_DRAM;
  }

  Serial.printf("PSRAM: %s\n", hasPSRAM ? "Detected" : "Not detected");

  // -------- CAMERA INIT --------
  esp_err_t cameraResult = esp_camera_init(&config);

  if (cameraResult != ESP_OK) {

    Serial.printf("Camera init failed: 0x%x\n", cameraResult);
    Serial.println("Cek: Tools > PSRAM = Enabled, board AI Thinker, dan kabel kamera.");
    return;
  }

  cameraReady = true;

  sensor_t *sensor = esp_camera_sensor_get();

  if (sensor) {

    Serial.printf("Camera sensor PID: 0x%04X (OV5640 = 0x5640)\n", sensor->id.PID);

    // Nilai awal, sama dengan bawaan dashboard
    sensor->set_framesize(sensor, FRAMESIZE_VGA);
    sensor->set_quality(sensor, 12);  // titik awal, lalu diatur otomatis oleh auto-bitrate
    sensor->set_brightness(sensor, 1);
    sensor->set_contrast(sensor, 0);
    sensor->set_saturation(sensor, -2);
    sensor->set_vflip(sensor, 1);
    sensor->set_hmirror(sensor, 0);
  }

  // -------- WIFI (WiFiManager) --------
  // Kamera mencoba hotspot yang tersimpan. Jika tidak ketemu atau belum ada,
  // kamera membuat Wi-Fi "HELIX-CAM-SETUP" untuk memilih hotspot baru dari HP.
  WiFi.setHostname("HELIX-CAM");  // nama ini tampil di daftar perangkat hotspot
  WiFi.mode(WIFI_STA);

  WiFiManager wm;
  wm.setTitle("HELIX CAM");
  wm.setConnectTimeout(20);        // coba hotspot tersimpan selama 20 detik
  wm.setConfigPortalTimeout(180);  // portal aktif 3 menit, lalu kamera restart

  Serial.println("Menyambung ke hotspot tersimpan...");

  if (!wm.autoConnect(PORTAL_NAME)) {

    Serial.println("Portal habis waktu. Restart...");
    delay(1000);
    ESP.restart();
  }

  WiFi.setSleep(false);                   // matikan hemat daya Wi-Fi agar video lancar
  WiFi.setTxPower(WIFI_POWER_19_5dBm);    // daya pancar maksimum
  WiFi.setAutoReconnect(true);

  Serial.printf("WiFi connected: %s (sinyal %d dBm)\n", WiFi.SSID().c_str(), WiFi.RSSI());

  // -------- ROUTE --------
  controlServer.on("/", HTTP_GET, handleRoot);
  controlServer.on("/status", HTTP_GET, handleStatus);
  controlServer.on("/control", HTTP_GET, handleControl);
  controlServer.on("/flash", HTTP_GET, handleFlash);
  controlServer.on("/capture", HTTP_GET, handleCapture);
  controlServer.on("/wifi-reset", HTTP_GET, handleWifiReset);
  controlServer.on("/control", HTTP_OPTIONS, handleOptions);
  controlServer.on("/flash", HTTP_OPTIONS, handleOptions);
  controlServer.begin();

  startStreamServer();

  Serial.println();
  Serial.println("==============================================");
  Serial.print("ALAMAT IP KAMERA : ");
  Serial.println(WiFi.localIP());
  Serial.println("Ketik alamat IP ini di aplikasi Pantau Kamera.");
  Serial.print("Tes foto         : http://");
  Serial.print(WiFi.localIP());
  Serial.println("/capture");
  Serial.print("Ganti hotspot    : http://");
  Serial.print(WiFi.localIP());
  Serial.println("/wifi-reset?ok=1");
  Serial.println("==============================================");
}

void loop() {

  if (!cameraReady) {

    Serial.println("Kamera belum siap. Perbaiki error di atas lalu upload ulang.");
    delay(5000);
    return;
  }

  controlServer.handleClient();

  // Jika hotspot hilang lebih dari 30 detik (mis. hotspot diganti), restart supaya
  // kamera mencoba lagi dan membuka portal pengaturan Wi-Fi bila hotspot lama tidak ada.
  static unsigned long lastCheck = 0;
  static unsigned long lostSince = 0;

  if (millis() - lastCheck > 2000) {

    lastCheck = millis();

    if (WiFi.status() == WL_CONNECTED) {

      lostSince = 0;

    } else if (lostSince == 0) {

      lostSince = millis();
      Serial.println("WiFi putus, menyambung ulang...");

    } else if (millis() - lostSince > 30000) {

      Serial.println("Hotspot tidak ditemukan. Restart untuk membuka portal Wi-Fi...");
      delay(500);
      ESP.restart();
    }
  }

  delay(2);
}