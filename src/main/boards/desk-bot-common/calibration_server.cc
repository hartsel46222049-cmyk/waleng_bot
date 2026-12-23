#include "calibration_server.h"

#include "config.h"
#include "settings.h"

#include <driver/ledc.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <esp_wifi_default.h>
#include <lwip/sockets.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define TAG "HeadCal"

namespace {
constexpr char kNvsNamespace[] = "headcal";
constexpr char kApSsid[] = "JT_CAT";
constexpr char kApPassword[] = "12345678";  // >= 8 chars for WPA2; "" = open AP

int Clamp(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// Reads a signed integer query parameter (e.g. "pan=-5"); returns `def` if absent.
int QueryInt(httpd_req_t* req, const char* query, const char* key, int def) {
    char value[16];
    if (httpd_query_key_value(query, key, value, sizeof(value)) == ESP_OK) {
        return atoi(value);
    }
    return def;
}
}  // namespace

CalibrationServer::Calibration CalibrationServer::Load() {
    Settings settings(kNvsNamespace);
    Calibration cal;
    cal.pan_center = settings.GetInt("pan_center", SERVO_PAN_CENTER_DEG);
    cal.pan_min = settings.GetInt("pan_min", SERVO_PAN_CENTER_DEG - HEAD_PAN_LIMIT_DEG);
    cal.pan_max = settings.GetInt("pan_max", SERVO_PAN_CENTER_DEG + HEAD_PAN_LIMIT_DEG);
    cal.tilt_center = settings.GetInt("tilt_center", SERVO_TILT_CENTER_DEG);
    cal.tilt_min = settings.GetInt("tilt_min", SERVO_TILT_CENTER_DEG - HEAD_TILT_DOWN_LIMIT_DEG);
    cal.tilt_max = settings.GetInt("tilt_max", SERVO_TILT_CENTER_DEG + HEAD_TILT_UP_LIMIT_DEG);
    return cal;
}

void CalibrationServer::Save(const Calibration& cal) {
    Settings settings(kNvsNamespace, true);
    settings.SetInt("pan_center", cal.pan_center);
    settings.SetInt("pan_min", cal.pan_min);
    settings.SetInt("pan_max", cal.pan_max);
    settings.SetInt("tilt_center", cal.tilt_center);
    settings.SetInt("tilt_min", cal.tilt_min);
    settings.SetInt("tilt_max", cal.tilt_max);
}

bool CalibrationServer::ConsumeRequest() {
    Settings settings(kNvsNamespace, true);
    bool requested = settings.GetInt("req", 0) == 1;
    if (requested) {
        settings.SetInt("req", 0);  // one-shot: don't loop back into calibration
    }
    return requested;
}

void CalibrationServer::RequestAndReboot() {
    {
        Settings settings(kNvsNamespace, true);
        settings.SetInt("req", 1);
    }
    ESP_LOGI(TAG, "Rebooting into calibration mode (JT_CAT)");
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void CalibrationServer::Apply(int pan_angle, int tilt_angle) {
    if (pan_ != nullptr) {
        pan_->SetAngle(static_cast<float>(Clamp(pan_angle, 0, 180)));
    }
    if (tilt_ != nullptr) {
        tilt_->SetAngle(static_cast<float>(Clamp(tilt_angle, 0, 180)));
    }
}

void CalibrationServer::Start() {
    cal_ = Load();

    // Drive the servos in absolute angles: center 0, no invert, so SetAngle(a)
    // writes the absolute angle a directly.
    AngleServo::InitTimer();
    pan_ = new AngleServo(SERVO_PAN_GPIO, LEDC_CHANNEL_0, 0.0f, false);
    tilt_ = new AngleServo(SERVO_TILT_GPIO, LEDC_CHANNEL_1, 0.0f, false);
    // Soft start: move the servos to center one at a time (see AngleServo) so their
    // startup currents don't stack into a brown-out spike. Stagger ~300 ms, matching
    // kServoStaggerMs in head_controller.cc.
    pan_->SetAngle(static_cast<float>(Clamp(cal_.pan_center, 0, 180)));
    vTaskDelay(pdMS_TO_TICKS(300));
    tilt_->SetAngle(static_cast<float>(Clamp(cal_.tilt_center, 0, 180)));

    face_.Init(DISPLAY_I2C_SDA_PIN, DISPLAY_I2C_SCL_PIN, DISPLAY_I2C_ADDR, DISPLAY_MIRROR_X,
               DISPLAY_MIRROR_Y);
    face_.Show(Face::Expression::kNeutral);

    StartAccessPoint();
    StartDnsServer();
    StartWebServer();
    ESP_LOGI(TAG, "Calibration ready: join Wi-Fi \"%s\" then open http://192.168.4.1/", kApSsid);
}

void CalibrationServer::StartAccessPoint() {
    // These may already be set up by the application; ignore "already done".
    esp_netif_init();
    esp_err_t loop_err = esp_event_loop_create_default();
    if (loop_err != ESP_OK && loop_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(loop_err);
    }
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_config));

    wifi_config_t ap_config = {};
    std::strncpy(reinterpret_cast<char*>(ap_config.ap.ssid), kApSsid, sizeof(ap_config.ap.ssid));
    ap_config.ap.ssid_len = std::strlen(kApSsid);
    ap_config.ap.channel = 1;
    ap_config.ap.max_connection = 2;
    if (std::strlen(kApPassword) >= 8) {
        std::strncpy(reinterpret_cast<char*>(ap_config.ap.password), kApPassword,
                     sizeof(ap_config.ap.password));
        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap_config.ap.authmode = WIFI_AUTH_OPEN;
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_start());
}

// Minimal captive-portal DNS: answer every A query with 192.168.4.1 so phones
// pop the calibration page automatically.
void CalibrationServer::StartDnsServer() {
    xTaskCreate(
        [](void*) {
            int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock < 0) {
                ESP_LOGW(TAG, "DNS socket failed; captive portal disabled");
                vTaskDelete(nullptr);
                return;
            }
            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            addr.sin_port = htons(53);
            if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
                ESP_LOGW(TAG, "DNS bind failed; captive portal disabled");
                close(sock);
                vTaskDelete(nullptr);
                return;
            }
            uint8_t buf[256];
            while (true) {
                sockaddr_in from = {};
                socklen_t from_len = sizeof(from);
                int len = recvfrom(sock, buf, sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&from), &from_len);
                if (len < 12) {
                    continue;
                }
                // Turn the query into an answer for the same name -> 192.168.4.1.
                buf[2] |= 0x80;  // QR = response
                buf[3] |= 0x80;  // RA
                buf[6] = 0x00;
                buf[7] = 0x01;  // ANCOUNT = 1
                if (len + 16 > static_cast<int>(sizeof(buf))) {
                    continue;
                }
                uint8_t* p = buf + len;
                *p++ = 0xC0;  // pointer to the question's name
                *p++ = 0x0C;
                *p++ = 0x00; *p++ = 0x01;  // type A
                *p++ = 0x00; *p++ = 0x01;  // class IN
                *p++ = 0x00; *p++ = 0x00; *p++ = 0x00; *p++ = 0x3C;  // TTL 60
                *p++ = 0x00; *p++ = 0x04;  // RDLENGTH 4
                *p++ = 192; *p++ = 168; *p++ = 4; *p++ = 1;
                sendto(sock, buf, p - buf, 0, reinterpret_cast<sockaddr*>(&from), from_len);
            }
        },
        "head_cal_dns", 4096, nullptr, 3, nullptr);
}

esp_err_t CalibrationServer::SendStateJson(httpd_req_t* req) {
    char json[192];
    snprintf(json, sizeof(json),
             "{\"pan_center\":%d,\"pan_min\":%d,\"pan_max\":%d,"
             "\"tilt_center\":%d,\"tilt_min\":%d,\"tilt_max\":%d}",
             cal_.pan_center, cal_.pan_min, cal_.pan_max, cal_.tilt_center, cal_.tilt_min,
             cal_.tilt_max);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

esp_err_t CalibrationServer::HandleGetState(httpd_req_t* req) {
    return SendStateJson(req);
}

esp_err_t CalibrationServer::HandleCenter(httpd_req_t* req) {
    char query[128] = {};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    int dpan = QueryInt(req, query, "pan", 0);
    int dtilt = QueryInt(req, query, "tilt", 0);
    cal_.pan_center = Clamp(cal_.pan_center + dpan, cal_.pan_min, cal_.pan_max);
    cal_.tilt_center = Clamp(cal_.tilt_center + dtilt, cal_.tilt_min, cal_.tilt_max);
    Apply(cal_.pan_center, cal_.tilt_center);
    Save(cal_);
    return SendStateJson(req);
}

esp_err_t CalibrationServer::HandleRange(httpd_req_t* req) {
    char query[128] = {};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    int show_pan = cal_.pan_center;
    int show_tilt = cal_.tilt_center;
    if (int d = QueryInt(req, query, "pan_min", 0)) {
        cal_.pan_min = Clamp(cal_.pan_min + d, 0, cal_.pan_center);
        show_pan = cal_.pan_min;
    }
    if (int d = QueryInt(req, query, "pan_max", 0)) {
        cal_.pan_max = Clamp(cal_.pan_max + d, cal_.pan_center, 180);
        show_pan = cal_.pan_max;
    }
    if (int d = QueryInt(req, query, "tilt_min", 0)) {
        cal_.tilt_min = Clamp(cal_.tilt_min + d, 0, cal_.tilt_center);
        show_tilt = cal_.tilt_min;
    }
    if (int d = QueryInt(req, query, "tilt_max", 0)) {
        cal_.tilt_max = Clamp(cal_.tilt_max + d, cal_.tilt_center, 180);
        show_tilt = cal_.tilt_max;
    }
    Apply(show_pan, show_tilt);
    Save(cal_);
    return SendStateJson(req);
}

esp_err_t CalibrationServer::HandleReset(httpd_req_t* req) {
    cal_.pan_center = SERVO_PAN_CENTER_DEG;
    cal_.pan_min = SERVO_PAN_CENTER_DEG - HEAD_PAN_LIMIT_DEG;
    cal_.pan_max = SERVO_PAN_CENTER_DEG + HEAD_PAN_LIMIT_DEG;
    cal_.tilt_center = SERVO_TILT_CENTER_DEG;
    cal_.tilt_min = SERVO_TILT_CENTER_DEG - HEAD_TILT_DOWN_LIMIT_DEG;
    cal_.tilt_max = SERVO_TILT_CENTER_DEG + HEAD_TILT_UP_LIMIT_DEG;
    Apply(cal_.pan_center, cal_.tilt_center);
    Save(cal_);
    return SendStateJson(req);
}

namespace {
const char kPage[] =
    "<!doctype html><html lang=\"zh\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1,maximum-scale=1,"
    "user-scalable=no\"><title>\xE6\xA1\x8C\xE9\x9D\xA2\xE6\x9C\xBA\xE5\x99\xA8\xE4\xBA\xBA"
    "\xE6\xA0\xA1\xE5\x87\x86</title><style>"
    "*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent;"
    "user-select:none}body{font-family:-apple-system,'PingFang SC','Microsoft YaHei',sans-serif;"
    "background:#0f172a;color:#e2e8f0;min-height:100vh;padding:16px;display:flex;flex-direction:"
    "column;align-items:center}h1{font-size:19px;margin:6px 0 2px;color:#38bdf8}"
    ".sub{font-size:11px;color:#94a3b8;margin-bottom:14px}"
    ".card{background:#1e293b;border:1px solid rgba(148,163,184,.15);border-radius:14px;"
    "padding:14px;width:100%;max-width:420px;margin-bottom:12px}"
    ".card h2{font-size:12px;color:#94a3b8;margin-bottom:12px;letter-spacing:1px}"
    ".row{display:flex;align-items:center;justify-content:space-between;margin-bottom:10px}"
    ".row:last-child{margin-bottom:0}.lbl{font-size:13px;color:#cbd5e1}"
    ".grp{display:flex;align-items:center;gap:10px}"
    ".grp b{min-width:40px;text-align:center;font-size:15px;font-variant-numeric:tabular-nums}"
    "button{border:none;border-radius:8px;background:#334155;color:#38bdf8;font-size:18px;"
    "width:36px;height:36px;cursor:pointer}button:active{transform:scale(.9)}"
    ".reset{margin-top:6px;width:100%;height:42px;border-radius:10px;background:rgba(239,68,68,.12);"
    "color:#f87171;font-size:14px}.hint{font-size:11px;color:#64748b;text-align:center;margin:2px 0 20px}"
    "</style></head><body><h1>\xE6\xA1\x8C\xE9\x9D\xA2\xE6\x9C\xBA\xE5\x99\xA8\xE4\xBA\xBA</h1>"
    "<div class=\"sub\">\xE8\x88\xB5\xE6\x9C\xBA\xE6\xA0\xA1\xE5\x87\x86 \xC2\xB7 "
    "\xE8\x87\xAA\xE5\x8A\xA8\xE4\xBF\x9D\xE5\xAD\x98</div>"
    "<div class=\"card\"><h2>\xE8\x84\x96\xE5\xAD\x90 \xC2\xB7 \xE5\xB7\xA6\xE5\x8F\xB3</h2>"
    "<div class=\"row\"><span class=\"lbl\">\xE4\xB8\xAD\xE5\xBF\x83</span><div class=\"grp\">"
    "<button onclick=\"c('pan',-1)\">-</button><b id=\"pc\">-</b><button onclick=\"c('pan',1)\">+</button></div></div>"
    "<div class=\"row\"><span class=\"lbl\">\xE6\x9C\x80\xE5\xB0\x8F</span><div class=\"grp\">"
    "<button onclick=\"r('pan_min',-1)\">-</button><b id=\"pmin\">-</b><button onclick=\"r('pan_min',1)\">+</button></div></div>"
    "<div class=\"row\"><span class=\"lbl\">\xE6\x9C\x80\xE5\xA4\xA7</span><div class=\"grp\">"
    "<button onclick=\"r('pan_max',-1)\">-</button><b id=\"pmax\">-</b><button onclick=\"r('pan_max',1)\">+</button></div></div></div>"
    "<div class=\"card\"><h2>\xE5\xA4\xB4\xE9\x83\xA8 \xC2\xB7 \xE4\xB8\x8A\xE4\xB8\x8B</h2>"
    "<div class=\"row\"><span class=\"lbl\">\xE4\xB8\xAD\xE5\xBF\x83</span><div class=\"grp\">"
    "<button onclick=\"c('tilt',-1)\">-</button><b id=\"tc\">-</b><button onclick=\"c('tilt',1)\">+</button></div></div>"
    "<div class=\"row\"><span class=\"lbl\">\xE6\x9C\x80\xE5\xB0\x8F</span><div class=\"grp\">"
    "<button onclick=\"r('tilt_min',-1)\">-</button><b id=\"tmin\">-</b><button onclick=\"r('tilt_min',1)\">+</button></div></div>"
    "<div class=\"row\"><span class=\"lbl\">\xE6\x9C\x80\xE5\xA4\xA7</span><div class=\"grp\">"
    "<button onclick=\"r('tilt_max',-1)\">-</button><b id=\"tmax\">-</b><button onclick=\"r('tilt_max',1)\">+</button></div></div></div>"
    "<div class=\"card\"><button class=\"reset\" onclick=\"rs()\">\xE6\x81\xA2\xE5\xA4\x8D"
    "\xE9\xBB\x98\xE8\xAE\xA4\xE8\xAE\xBE\xE7\xBD\xAE</button></div>"
    "<div class=\"hint\">\xE6\xA0\xA1\xE5\x87\x86\xE5\xAE\x8C\xE6\x88\x90\xE5\x90\x8E\xE9\x87\x8D"
    "\xE5\x90\xAF\xE8\xAE\xBE\xE5\xA4\x87\xE5\x8D\xB3\xE5\x8F\xAF</div>"
    "<script>function u(j){pc.textContent=j.pan_center;pmin.textContent=j.pan_min;"
    "pmax.textContent=j.pan_max;tc.textContent=j.tilt_center;tmin.textContent=j.tilt_min;"
    "tmax.textContent=j.tilt_max}function g(q){fetch(q).then(r=>r.json()).then(u)}"
    "function c(a,d){g('/api/calibration?'+a+'='+d)}function r(a,d){g('/api/range?'+a+'='+d)}"
    "function rs(){g('/api/reset')}g('/api/calibration');</script></body></html>";
}  // namespace

esp_err_t CalibrationServer::HandleRoot(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kPage, HTTPD_RESP_USE_STRLEN);
}

void CalibrationServer::StartWebServer() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 10;
    if (httpd_start(&http_, &config) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start web server");
        return;
    }

    auto dispatch = [](httpd_req_t* req) -> esp_err_t {
        auto* self = static_cast<CalibrationServer*>(req->user_ctx);
        const char* uri = req->uri;
        if (strncmp(uri, "/api/calibration", 16) == 0) {
            return self->HandleCenter(req);
        }
        if (strncmp(uri, "/api/range", 10) == 0) {
            return self->HandleRange(req);
        }
        if (strncmp(uri, "/api/reset", 10) == 0) {
            return self->HandleReset(req);
        }
        if (strncmp(uri, "/api/state", 10) == 0) {
            return self->HandleGetState(req);
        }
        // Captive-portal probes and everything else -> the calibration page.
        return self->HandleRoot(req);
    };

    httpd_uri_t handler = {};
    handler.uri = "/*";
    handler.method = HTTP_GET;
    handler.handler = dispatch;
    handler.user_ctx = this;
    httpd_register_uri_handler(http_, &handler);
}
