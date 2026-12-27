// ESP32-CAM (AI-Thinker): low-delay streaming with FreeRTOS.
// cameraTask is the only code that touches the camera (gatekeeper).
// HTTP handlers only read the newest frame, protected by a mutex.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_camera.h>
#include <esp_http_server.h>

// Your router (the ESP32 works on 2.4 GHz only)
const char *WIFI_SSID = "YOUR_ROUTER_NAME";
const char *WIFI_PASS = "YOUR_ROUTER_PASSWORD";

const framesize_t LIVE_SIZE = FRAMESIZE_VGA;    // 640x480
const framesize_t STILL_SIZE = FRAMESIZE_UXGA;  // 1600x1200
const size_t LIVE_MAX = 100 * 1024;
const size_t STILL_MAX = 500 * 1024;

struct Frame {
  uint8_t *data;
  size_t len;
  uint32_t number;
};

static Frame live, still;
static SemaphoreHandle_t frameMutex;    // protects live and still
static SemaphoreHandle_t stillRequest;  // handler -> camera task
static SemaphoreHandle_t stillReady;    // camera task -> handler

static void store(Frame &dst, size_t maxLen, camera_fb_t *fb) {
  if (fb->len > maxLen) return;
  xSemaphoreTake(frameMutex, portMAX_DELAY);
  memcpy(dst.data, fb->buf, fb->len);
  dst.len = fb->len;
  dst.number++;
  xSemaphoreGive(frameMutex);
}

static void dropFrames(int count) {
  for (int i = 0; i < count; i++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) esp_camera_fb_return(fb);
  }
}

static void cameraTask(void *) {
  sensor_t *sensor = esp_camera_sensor_get();
  for (;;) {
    bool wantStill = xSemaphoreTake(stillRequest, 0) == pdTRUE;
    if (wantStill) {
      sensor->set_framesize(sensor, STILL_SIZE);
      dropFrames(2);  // skip old small frames
    }

    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) {
      if (wantStill) {
        if (fb->width == 1600) {
          store(still, STILL_MAX, fb);
          xSemaphoreGive(stillReady);
        }
      } else if (fb->width == 640) {
        store(live, LIVE_MAX, fb);
      }
      esp_camera_fb_return(fb);
    }

    if (wantStill) {
      sensor->set_framesize(sensor, LIVE_SIZE);
      dropFrames(1);
    }
    vTaskDelay(1);
  }
}

// Copy a frame out so that the mutex is not held while sending over Wi-Fi.
static size_t copyFrame(const Frame &src, uint8_t *dst, uint32_t *number) {
  xSemaphoreTake(frameMutex, portMAX_DELAY);
  size_t len = src.len;
  memcpy(dst, src.data, len);
  if (number) *number = src.number;
  xSemaphoreGive(frameMutex);
  return len;
}

static esp_err_t sendJpeg(httpd_req_t *req, const Frame &src, size_t maxLen) {
  uint8_t *copy = (uint8_t *)ps_malloc(maxLen);
  if (!copy) return httpd_resp_send_500(req);
  size_t len = copyFrame(src, copy, nullptr);
  esp_err_t result;
  if (len == 0) {
    result = httpd_resp_send_500(req);
  } else {
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    result = httpd_resp_send(req, (const char *)copy, len);
  }
  free(copy);
  return result;
}

static esp_err_t liveHandler(httpd_req_t *req) {
  return sendJpeg(req, live, LIVE_MAX);
}

static esp_err_t stillHandler(httpd_req_t *req) {
  xSemaphoreTake(stillReady, 0);  // clear an old signal
  xSemaphoreGive(stillRequest);
  if (xSemaphoreTake(stillReady, pdMS_TO_TICKS(6000)) != pdTRUE) {
    return httpd_resp_send_500(req);
  }
  return sendJpeg(req, still, STILL_MAX);
}

static esp_err_t pageHandler(httpd_req_t *req) {
  const char *page =
      "<meta name=viewport content='width=device-width'>"
      "<img id=v style='width:100%'><p><a href=/capture.jpg>Take photo</a></p>"
      "<script>v.src='http://'+location.hostname+':81/stream'</script>";
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
}

// MJPEG stream. A slow viewer skips frames, so delay does not build up.
static esp_err_t streamHandler(httpd_req_t *req) {
  uint8_t *copy = (uint8_t *)ps_malloc(LIVE_MAX);
  if (!copy) return httpd_resp_send_500(req);
  httpd_resp_set_type(req, "multipart/x-mixed-replace; boundary=frame");

  uint32_t last = 0;
  esp_err_t result = ESP_OK;
  while (result == ESP_OK) {
    if (live.number == last) {
      vTaskDelay(pdMS_TO_TICKS(5));
      continue;
    }
    size_t len = copyFrame(live, copy, &last);
    char header[80];
    int n = snprintf(header, sizeof(header),
                     "\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
                     (unsigned)len);
    result = httpd_resp_send_chunk(req, header, n);
    if (result == ESP_OK) result = httpd_resp_send_chunk(req, (const char *)copy, len);
  }
  free(copy);
  return result;
}

static void addRoute(httpd_handle_t server, const char *path,
                     esp_err_t (*handler)(httpd_req_t *)) {
  httpd_uri_t route = {};
  route.uri = path;
  route.method = HTTP_GET;
  route.handler = handler;
  httpd_register_uri_handler(server, &route);
}

static void startServers() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.stack_size = 8192;
  config.lru_purge_enable = true;

  httpd_handle_t web = nullptr;
  if (httpd_start(&web, &config) == ESP_OK) {
    addRoute(web, "/", pageHandler);
    addRoute(web, "/cam-lo.jpg", liveHandler);
    addRoute(web, "/cam-mid.jpg", liveHandler);
    addRoute(web, "/cam-hi.jpg", stillHandler);
    addRoute(web, "/capture.jpg", stillHandler);
  }

  // A separate server, so the endless stream does not block the others.
  config.server_port = 81;
  config.ctrl_port += 1;
  httpd_handle_t stream = nullptr;
  if (httpd_start(&stream, &config) == ESP_OK) {
    addRoute(stream, "/stream", streamHandler);
  }
}

static bool startCamera() {
  camera_config_t c = {};
  // AI-Thinker pins
  c.pin_pwdn = 32;
  c.pin_reset = -1;
  c.pin_xclk = 0;
  c.pin_sccb_sda = 26;
  c.pin_sccb_scl = 27;
  c.pin_d7 = 35;
  c.pin_d6 = 34;
  c.pin_d5 = 39;
  c.pin_d4 = 36;
  c.pin_d3 = 21;
  c.pin_d2 = 19;
  c.pin_d1 = 18;
  c.pin_d0 = 5;
  c.pin_vsync = 25;
  c.pin_href = 23;
  c.pin_pclk = 22;

  c.xclk_freq_hz = 20000000;
  c.ledc_timer = LEDC_TIMER_0;
  c.ledc_channel = LEDC_CHANNEL_0;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = STILL_SIZE;  // reserve buffers for the largest size
  c.jpeg_quality = 12;        // lower number = better quality, bigger file
  c.fb_count = 2;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;  // always the newest frame

  if (esp_camera_init(&c) != ESP_OK) return false;

  sensor_t *sensor = esp_camera_sensor_get();
  sensor->set_hmirror(sensor, 1);
  sensor->set_vflip(sensor, 0);
  sensor->set_framesize(sensor, LIVE_SIZE);
  return true;
}

void setup() {
  Serial.begin(115200);

  live.data = (uint8_t *)ps_malloc(LIVE_MAX);
  still.data = (uint8_t *)ps_malloc(STILL_MAX);
  frameMutex = xSemaphoreCreateMutex();
  stillRequest = xSemaphoreCreateBinary();
  stillReady = xSemaphoreCreateBinary();

  if (!live.data || !still.data || !startCamera()) {
    Serial.println("CAMERA or PSRAM FAIL, restarting");
    delay(3000);
    ESP.restart();
  }

  WiFi.mode(WIFI_STA);  // join the router, no own access point
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setSleep(false);  // Wi-Fi power saving adds delay
  Serial.print("Connecting to router");
  for (int i = 0; WiFi.status() != WL_CONNECTED; i++) {
    if (i == 60) ESP.restart();  // 30 seconds without success
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  xTaskCreatePinnedToCore(cameraTask, "camera", 4096, nullptr, 2, nullptr, 1);
  startServers();

  Serial.print("Open http://");
  Serial.println(WiFi.localIP());
}

void loop() {
  vTaskDelete(nullptr);  // all work is done in tasks
}
