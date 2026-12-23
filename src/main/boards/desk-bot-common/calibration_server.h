#ifndef _CALIBRATION_SERVER_H_
#define _CALIBRATION_SERVER_H_

#include "angle_servo.h"
#include "face.h"

#include <esp_http_server.h>

// On-demand calibration mode, ported from the original firmware's web page.
//
// It runs on its OWN boot (the board reboots into it when BOOT is held) so it
// can take sole ownership of Wi-Fi and never fights xiaozhi's Wi-Fi manager.
// It brings up a "JT_CAT" soft-AP with a captive portal, drives the two servos
// live so you can see the head move, and saves the pan/tilt center and range to
// NVS. HeadController reads those values on a normal boot.
//
// NVS namespace "headcal", all int16 degrees of absolute servo angle:
//   pan_center / pan_min / pan_max, tilt_center / tilt_min / tilt_max
class CalibrationServer {
public:
    // Absolute servo angles (0..180). Loaded from NVS, falling back to config.h.
    struct Calibration {
        int pan_center;
        int pan_min;
        int pan_max;
        int tilt_center;
        int tilt_min;
        int tilt_max;
    };

    // Reads the saved calibration (or config defaults) into `out`.
    static Calibration Load();
    // Returns true if BOOT asked to enter calibration on this boot, clearing
    // the one-shot flag so the next reboot is normal.
    static bool ConsumeRequest();
    // Sets the one-shot flag and reboots into calibration mode. Never returns.
    static void RequestAndReboot();

    // Brings up the servos, soft-AP, captive DNS and web server. Returns after
    // everything is started; the server then runs on its own tasks.
    void Start();

private:
    static void Save(const Calibration& cal);

    void StartAccessPoint();
    void StartDnsServer();
    void StartWebServer();
    void Apply(int pan_angle, int tilt_angle);  // absolute angles -> servos

    esp_err_t HandleRoot(httpd_req_t* req);
    esp_err_t HandleGetState(httpd_req_t* req);
    esp_err_t HandleCenter(httpd_req_t* req);   // /api/calibration?pan=±n&tilt=±n
    esp_err_t HandleRange(httpd_req_t* req);    // /api/range?pan_min=±n ...
    esp_err_t HandleReset(httpd_req_t* req);
    esp_err_t SendStateJson(httpd_req_t* req);

    Calibration cal_{};
    AngleServo* pan_ = nullptr;
    AngleServo* tilt_ = nullptr;
    Face face_;
    httpd_handle_t http_ = nullptr;
};

#endif  // _CALIBRATION_SERVER_H_
