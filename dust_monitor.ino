/*************************************************************************
 *  LinkX Dust Monitor — GP2Y1010AU0F Live PM Density Dashboard
 *  Board   : Gbro STEM AI Robotics ESP32-S3 (LinkX Dev Board)
 *
 *  *** HARDWARE CORRECTION (same issue as the other analog-sensor
 *  projects in this series) ***
 *  ESP32-S3 GPIOs above 20 are digital-only. This build wires the
 *  analog Vo output to GPIO6 (ADC1), corrected from the original IO41.
 *  The LED-drive control pin doesn't need ADC, so it stays a plain
 *  digital output on GPIO42 as originally planned.
 *
 *  SENSOR DRIVE TIMING: The GP2Y1010AU0F has an internal IR LED that
 *  must be pulsed with a precise sequence (per the Sharp datasheet /
 *  the widely-used Arduino reference sketch): drive the LED pin LOW,
 *  wait 280us, sample the analog output, wait 40us more, drive the LED
 *  pin HIGH, then wait out the rest of a 10ms cycle. This firmware
 *  reproduces that exact timing, then averages many cycles per reading
 *  for a stable value.
 *
 *  FEATURES
 *   - AP dashboard @ 192.168.4.1, WebSocket live PM density
 *   - RGB "status ring" (green/orange/red) matching the dashboard ring
 *   - Self-contained trend chart (canvas, no CDN)
 *   - Data logged to LittleFS every 5 minutes, CSV download, OTA
 *
 *  LIBRARIES REQUIRED: ESPAsyncWebServer, AsyncTCP, ArduinoJson, LittleFS, ArduinoOTA
 *  SETUP: Upload /data to LittleFS BEFORE flashing this sketch.
 *
 *  WIRING (GP2Y1010AU0F, via its included connector/breakout):
 *   V-LED -> 5V (through the sensor's built-in 150ohm + your own smoothing
 *             cap per the datasheet application circuit)
 *   LED-GND, GND -> GND
 *   Vo -> GPIO6         ILED (LED control) -> GPIO42
 *
 *  ACCURACY NOTE: The commonly-used conversion (density = 0.17*V - 0.1
 *  mg/m3) is an approximation from Sharp's application notes, not a lab
 *  calibration. Treat this as a relative trend indicator, similar to the
 *  MQ-135/MQ-2 projects in this series, not a certified PM2.5 meter.
 *************************************************************************/

#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <ArduinoOTA.h>

// ================= WIFI CONFIG =================
const char* AP_SSID     = "LinkX-DustMonitor";
const char* AP_PASSWORD = "12345678";
const char* STA_SSID     = "";
const char* STA_PASSWORD = "";

// ================= RGB + BUZZER =================
#define RED_PIN   45
#define GREEN_PIN 48
#define BLUE_PIN  47
#define BUZZER    14

// ================= DUST SENSOR (corrected analog pin, see note above) =================
#define DUST_MEASURE_PIN 6    // ADC1, corrected from the original IO41
#define DUST_LED_PIN     42   // digital only, no correction needed

const int pwmFreq = 5000;
const int pwmResolution = 8;
const float ADC_VREF = 3.3;
const float ADC_MAX = 4095.0;

const int SAMPLES_PER_READING = 20;   // ~20 x 10ms cycles = ~200ms per reading burst

// ================= STATE =================
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

float currentPM = 0;   // approx ug/m3
bool alarmActive = false;

unsigned long lastReadTime = 0;
const unsigned long READ_INTERVAL_MS = 1000;
unsigned long lastLogTime = 0;
const unsigned long LOG_INTERVAL_MS = 5UL * 60UL * 1000UL;

// ================= RGB / BUZZER =================
void setRGB(int r,int g,int b){ ledcWrite(RED_PIN,r); ledcWrite(GREEN_PIN,g); ledcWrite(BLUE_PIN,b); }
void rgbGood(){ setRGB(0,60,0); }
void rgbModerate(){ setRGB(120,90,0); }
void rgbUnhealthy(){ setRGB(150,0,0); }
void rgbBoot(){ setRGB(80,0,80); }
void beep(int times,int onMs,int offMs){
  for(int i=0;i<times;i++){ digitalWrite(BUZZER,HIGH); delay(onMs); digitalWrite(BUZZER,LOW); if(i<times-1) delay(offMs); }
}

// ================= LOGGING =================
void logEvent(const String &text){
  File f = LittleFS.open("/log.csv","a");
  if(!f) return;
  if(f.size() > 200000){
    f.close();
    LittleFS.remove("/log_old.csv");
    LittleFS.rename("/log.csv","/log_old.csv");
    f = LittleFS.open("/log.csv","a");
  }
  f.printf("%lu,%s\n", millis(), text.c_str());
  f.close();
}
void broadcastEvent(const String &text){
  logEvent(text);
  StaticJsonDocument<128> doc;
  doc["event"] = text;
  String out; serializeJson(doc, out);
  ws.textAll(out);
}
void logDustReading(float pm){
  File f = LittleFS.open("/dust_log.csv","a");
  if(!f) return;
  if(f.size() > 500000){
    f.close();
    LittleFS.remove("/dust_log_old.csv");
    LittleFS.rename("/dust_log.csv","/dust_log_old.csv");
    f = LittleFS.open("/dust_log.csv","a");
  }
  f.printf("%lu,%.1f\n", millis(), pm);
  f.close();
}

// ================= GP2Y1010AU0F DRIVE + READ (per Sharp reference timing) =================
int readOneDustCycle(){
  digitalWrite(DUST_LED_PIN, LOW);     // LED on
  delayMicroseconds(280);
  int raw = analogRead(DUST_MEASURE_PIN);
  delayMicroseconds(40);
  digitalWrite(DUST_LED_PIN, HIGH);    // LED off
  delayMicroseconds(9680);             // completes the 10ms cycle
  return raw;
}

void readSensor(){
  long total = 0;
  for(int i=0;i<SAMPLES_PER_READING;i++){
    total += readOneDustCycle();
  }
  int avgRaw = total / SAMPLES_PER_READING;
  float voltage = (avgRaw / ADC_MAX) * ADC_VREF;

  float densityMgM3 = 0.17 * voltage - 0.1;   // Sharp app-note approximation
  if(densityMgM3 < 0) densityMgM3 = 0;
  currentPM = densityMgM3 * 1000.0;           // mg/m3 -> approx ug/m3 for display

  bool nowAlarm = (currentPM > 75);
  if(nowAlarm && !alarmActive){
    rgbUnhealthy();
    beep(2,100,100);
    broadcastEvent("Air quality unhealthy: PM approx " + String(currentPM,0) + " ug/m3");
  } else if(!nowAlarm && alarmActive){
    broadcastEvent("PM levels back to acceptable range");
  }
  alarmActive = nowAlarm;

  if(!alarmActive){
    if(currentPM < 35) rgbGood();
    else rgbModerate();
  }
}

// ================= WEBSOCKET =================
void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len){
  // Read-only dashboard, no command handling needed
}

// ================= SETUP =================
void setup(){
  Serial.begin(115200);
  delay(200);

  pinMode(BUZZER,OUTPUT);
  pinMode(DUST_LED_PIN, OUTPUT);
  digitalWrite(DUST_LED_PIN, HIGH);   // LED off by default (active LOW drive)

  ledcAttach(RED_PIN,pwmFreq,pwmResolution);
  ledcAttach(GREEN_PIN,pwmFreq,pwmResolution);
  ledcAttach(BLUE_PIN,pwmFreq,pwmResolution);
  rgbBoot();

  analogReadResolution(12);
  analogSetPinAttenuation(DUST_MEASURE_PIN, ADC_11db);

  if(!LittleFS.begin(true)){
    Serial.println("[ERR] LittleFS mount failed");
  } else {
    if(!LittleFS.exists("/log.csv")){ File f=LittleFS.open("/log.csv","w"); if(f){f.println("millis,event"); f.close();} }
    if(!LittleFS.exists("/dust_log.csv")){ File f=LittleFS.open("/dust_log.csv","w"); if(f){f.println("millis,pm_ugm3_approx"); f.close();} }
  }

  WiFi.mode(strlen(STA_SSID) ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASSWORD);
  Serial.print("[AP] IP: "); Serial.println(WiFi.softAPIP());
  if(strlen(STA_SSID)){
    WiFi.begin(STA_SSID, STA_PASSWORD);
    unsigned long start = millis();
    while(WiFi.status()!=WL_CONNECTED && millis()-start<8000) delay(300);
  }

  server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");
  server.serveStatic("/log.csv", LittleFS, "/log.csv");
  server.serveStatic("/dust_log.csv", LittleFS, "/dust_log.csv");
  server.onNotFound([](AsyncWebServerRequest *r){ r->send(404,"text/plain","Not found"); });
  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.begin();

  ArduinoOTA.setHostname("linkx-dustmonitor");
  ArduinoOTA.onStart([](){ rgbBoot(); });
  ArduinoOTA.begin();

  beep(2,60,80);
  logEvent("Boot complete");
  Serial.println("Connect to WiFi \"LinkX-DustMonitor\" and open http://192.168.4.1");

  readSensor();
  lastReadTime = millis();
  lastLogTime = millis();
}

// ================= LOOP =================
void loop(){
  ArduinoOTA.handle();
  ws.cleanupClients();
  unsigned long now = millis();

  // NOTE: readSensor() blocks for ~200ms (20 x 10ms drive cycles) - this is
  // intentional and matches the sensor's required timing; OTA/WS housekeeping
  // still run every loop() between reading bursts.
  if(now - lastReadTime >= READ_INTERVAL_MS){
    lastReadTime = now;
    readSensor();

    StaticJsonDocument<96> doc;
    doc["pm"] = currentPM;
    String out; serializeJson(doc, out);
    ws.textAll(out);
  }

  if(now - lastLogTime >= LOG_INTERVAL_MS){
    lastLogTime = now;
    logDustReading(currentPM);
  }
}
