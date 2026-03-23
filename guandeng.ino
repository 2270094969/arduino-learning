
#include <WiFi.h>
#include <time.h>
#include <driver/ledc.h>

const char* WIFI_SSID = "208";
const char* WIFI_PASS = "208208208";

const long TIMEZONE_OFFSET_SEC = 8 * 3600; // UTC+8
const char* NTP_SERVER_1 = "pool.ntp.org";
const char* NTP_SERVER_2 = "time.nist.gov";

// 舵机脚位：你标的是 D13 -> GPIO13
static const int SERVO_PIN = 13;

static const int ANGLE_RESET = 0;
static const int PWM_FREQ_HZ = 50;   // SG90 常见 50Hz
static const int PWM_RES_BITS = 16; // LEDC 分辨率

static const ledc_mode_t LEDC_SPEED_MODE = LEDC_HIGH_SPEED_MODE;
static const ledc_timer_t LEDC_TIMER_NUM = LEDC_TIMER_0;
static const ledc_channel_t LEDC_CHANNEL_NUM = LEDC_CHANNEL_0;

// SG90 常见脉宽范围（如不准可再校准）
static const int PULSE_MIN_US = 500;   // 0°
static const int PULSE_MAX_US = 2500;  // 180°

/*
  角度需求：
  - 通电自检 + 晚上触发：25°
  - 串口 test（不强制你改的话）：保持你当前逻辑为 15°
*/
static const int ANGLE_SELF_NIGHT = 40;  // ✅ 通电自检/晚上用
static const int ANGLE_SERIAL_TEST = 15; // 你当前代码里就是 15°

int lastTriggeredYday = -1;

static uint32_t usToDuty(uint32_t pulseUs) {
  const uint32_t periodUs = 1000000UL / PWM_FREQ_HZ;
  const uint32_t maxDuty = (1UL << PWM_RES_BITS) - 1;
  return (pulseUs * maxDuty) / periodUs;
}

void initServoPWM() {
  // timer
  ledc_timer_config_t timer_config = {};
  timer_config.speed_mode = LEDC_SPEED_MODE;
  timer_config.timer_num = LEDC_TIMER_NUM;
  timer_config.duty_resolution = (ledc_timer_bit_t)PWM_RES_BITS;
  timer_config.freq_hz = PWM_FREQ_HZ;
  timer_config.clk_cfg = LEDC_AUTO_CLK;
  ledc_timer_config(&timer_config);

  // channel
  ledc_channel_config_t channel_config = {};
  channel_config.speed_mode = LEDC_SPEED_MODE;
  channel_config.channel = LEDC_CHANNEL_NUM;
  channel_config.timer_sel = LEDC_TIMER_NUM;
  channel_config.intr_type = LEDC_INTR_DISABLE;
  channel_config.gpio_num = (gpio_num_t)SERVO_PIN;
  channel_config.duty = 0;
  channel_config.hpoint = 0;
  ledc_channel_config(&channel_config);
}

void setServoAngle(int angleDeg) {
  if (angleDeg < 0) angleDeg = 0;
  if (angleDeg > 180) angleDeg = 180;

  long pulseUs = PULSE_MIN_US + (long)angleDeg * (PULSE_MAX_US - PULSE_MIN_US) / 180L;
  uint32_t duty = usToDuty((uint32_t)pulseUs);

  ledc_set_duty(LEDC_SPEED_MODE, LEDC_CHANNEL_NUM, duty);
  ledc_update_duty(LEDC_SPEED_MODE, LEDC_CHANNEL_NUM);
}

// 规则：复位(0°) -> 转到目标角度 -> 再复位(0°)
void moveToAngleAndReset(int angleDeg) {
  setServoAngle(ANGLE_RESET);
  delay(300);

  setServoAngle(angleDeg);
  delay(900);

  setServoAngle(ANGLE_RESET);
  delay(300);
}

// 串口 test 默认动作（保持你之前的“15°逻辑”）
void moveServoTestAndReset() {
  moveToAngleAndReset(ANGLE_SERIAL_TEST);
}

// 通电自检/晚上动作（✅ 改为 25°）
void moveServoSelfNightAndReset() {
  moveToAngleAndReset(ANGLE_SELF_NIGHT);
}

// 周日~周四 23:00；周五~周六 23:59
bool shouldTriggerNow(const struct tm& t) {
  int wday = t.tm_wday; // 0=Sun ... 6=Sat
  int hour = t.tm_hour;
  int min  = t.tm_min;

  if (wday >= 0 && wday <= 4) { // Sun~Thu
    return (hour == 23 && min == 0);
  }
  if (wday == 5 || wday == 6) { // Fri~Sat
    return (hour == 23 && min == 59);
  }
  return false;
}

// 检查字符串是否全是数字（允许前导0）
bool isAllDigits(const String& s) {
  if (s.length() == 0) return false;
  for (int i = 0; i < (int)s.length(); i++) {
    char c = s[i];
    if (c < '0' || c > '9') return false;
  }
  return true;
}

// 支持：test / test10 / test0 / test90 / test<number>
void handleSerialCommand() {
  if (!Serial.available()) return;

  Serial.setTimeout(100);
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;

  line.toLowerCase();

  // test -> 默认动作（串口用 15°，复位）
  if (line == "test") {
    Serial.println("[SERIAL] test -> move 15° then reset(0°)");
    moveServoTestAndReset();
    Serial.println("[SERIAL] done.");
    return;
  }

  // test<number> -> move number° then reset(0°)
  if (line.startsWith("test")) {
    String numStr = line.substring(4); // "test" 后面的数字
    numStr.trim();

    if (!isAllDigits(numStr)) {
      Serial.println("[SERIAL] Invalid command. Examples: test10 / test0 / test90 / test20");
      return;
    }

    int angle = numStr.toInt();
    if (angle < 0) angle = 0;
    if (angle > 180) angle = 180;

    Serial.print("[SERIAL] ");
    Serial.print(line);
    Serial.print(" -> move ");
    Serial.print(angle);
    Serial.println("° then reset(0°)");

    moveToAngleAndReset(angle);
    Serial.println("[SERIAL] done.");
    return;
  }

  Serial.print("[SERIAL] Unknown command: ");
  Serial.println(line);
  Serial.println("[SERIAL] Try: test / test10 / test0 / test90 / test20 (0~180)");
}

void setup() {
  Serial.begin(115200);
  delay(300);

  initServoPWM();
  setServoAngle(ANGLE_RESET);
  delay(300);

  Serial.println("=== ESP32 DevKit V1 + SG90 定时程序启动 ===");
  Serial.println("串口命令支持：");
  Serial.println("  test     -> 15° 后复位（串口默认）");
  Serial.println("  test10   -> 10° 后复位");
  Serial.println("  test0    -> 0° 后复位");
  Serial.println("  test90   -> 90° 后复位");
  Serial.println("  test<number> -> 数字(0~180)后复位");
  Serial.println();

  // WiFi
  Serial.printf("Connecting to WiFi: %s\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  while (WiFi.status() != WL_CONNECTED) {
    delay(400);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected!");
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());

  // NTP
  configTime(TIMEZONE_OFFSET_SEC, 0, NTP_SERVER_1, NTP_SERVER_2);

  Serial.println("Waiting for NTP time sync...");
  time_t now = time(nullptr);
  while (now < 1700000000) {
    delay(500);
    Serial.print("#");
    now = time(nullptr);
  }
  Serial.println("\nTime synced!");

  struct tm local;
  localtime_r(&now, &local);
  Serial.print("Local time: ");
  Serial.println(asctime(&local));

  // ✅ 上电自检：转 25° 再复位
  Serial.println("[TEST] Servo action now... (25°)");
  moveServoSelfNightAndReset();
  Serial.println("[TEST] Done.");
}

void loop() {
  // 先处理串口
  handleSerialCommand();

  // 再处理定时逻辑
  time_t now = time(nullptr);
  if (now < 0) {
    delay(1000);
    return;
  }

  struct tm local;
  localtime_r(&now, &local);

  int currentYday = local.tm_yday; // 0..365
  if (shouldTriggerNow(local)) {
    if (currentYday != lastTriggeredYday) {
      lastTriggeredYday = currentYday;

      char buf[64];
      strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &local);
      Serial.print("Trigger at: ");
      Serial.println(buf);

      // ✅ 晚上触发：转 25° 再复位
      moveServoSelfNightAndReset();
      Serial.println("Servo action finished. (25°)");
    }
  }

  delay(1000);
}