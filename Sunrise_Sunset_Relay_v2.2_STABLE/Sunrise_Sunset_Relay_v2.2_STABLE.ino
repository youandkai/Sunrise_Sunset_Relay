/*
 * Sunrise/Sunset Relay Controller for Storefront Sign
 * ESP32 - STABLE Version 2.2
 * 
 * FIXES:
 * - Removed problematic watchdog timer (causing crashes)
 * - Simplified error handling
 * - Added state tracking to prevent unnecessary relay clicks
 * - Stable for 24/7 operation
 */

#include <WiFi.h>
#include <time.h>
#include <EEPROM.h>

// ================= USER CONFIG =================

// WiFi credentials - include your credentials.h file
#include "credentials.h"

// Location (Newton, MA area - Style Me storefront)
const float LATITUDE  = 42.3556;
const float LONGITUDE = -71.1340;

// Timezone - Eastern Time
const char* TZ_INFO = "EST5EDT,M3.2.0,M11.1.0";

// Hardware Pins
const int RELAY_PIN = 25;           // Relay control (through 1kΩ resistor)
const int STATUS_LED_PIN = 2;       // Built-in LED for status
const int OVERRIDE_BUTTON_PIN = 4;  // Manual override button (optional)

// Relay Configuration
const bool RELAY_ACTIVE_LOW = false;

// Timing Constants
const unsigned long WIFI_TIMEOUT_MS = 10000;
const unsigned long NTP_SYNC_DELAY_MS = 2000;
const unsigned long LOOP_INTERVAL_MS = 60000;        // Check every minute
const unsigned long TIME_VALID_THRESHOLD_MS = 3600000; // 1 hour

// =================================================

// EEPROM addresses for persistent storage
#define EEPROM_SIZE 64
#define ADDR_SUNRISE 0      // int (4 bytes)
#define ADDR_SUNSET 4       // int (4 bytes)
#define ADDR_VALID 8        // bool (1 byte)
#define EEPROM_MAGIC 0x42   // Magic number to verify EEPROM is initialized

// State variables
int sunriseMin = -1;
int sunsetMin  = -1;
bool hasSunData = false;
unsigned long lastValidTimeCheck = 0;
bool midnightRecalcDone = false;
bool manualOverride = false;
bool overrideState = false;
bool lastRelayState = false;  // Track last relay state to prevent unnecessary clicks

// Status LED blink patterns
enum BlinkPattern {
  BLINK_SOLID,      // All OK
  BLINK_SLOW,       // No sun data
  BLINK_FAST,       // No WiFi
  BLINK_DOUBLE      // Critical error
};

BlinkPattern currentPattern = BLINK_FAST;

// ------------------ Math helpers ------------------
double degToRad(double d) { return d * PI / 180.0; }
double radToDeg(double r) { return r * 180.0 / PI; }

// ---------------- Sunrise / Sunset Calculation ----------------
double calcSunTime(int dayOfYear, bool sunrise) {
  double lngHour = LONGITUDE / 15.0;
  double t = dayOfYear + ((sunrise ? 6 : 18) - lngHour) / 24.0;

  double M = (0.9856 * t) - 3.289;
  double L = M + (1.916 * sin(degToRad(M))) +
             (0.020 * sin(2 * degToRad(M))) + 282.634;
  
  while (L >= 360) L -= 360;
  while (L < 0) L += 360;

  double RA = radToDeg(atan(0.91764 * tan(degToRad(L))));
  
  // Ensure RA is in same quadrant as L
  double Lquadrant  = (floor(L / 90)) * 90;
  double RAquadrant = (floor(RA / 90)) * 90;
  RA = RA + (Lquadrant - RAquadrant);
  RA /= 15;

  double sinDec = 0.39782 * sin(degToRad(L));
  double cosDec = cos(asin(sinDec));

  double cosH =
    (cos(degToRad(90.833)) -
    (sinDec * sin(degToRad(LATITUDE)))) /
    (cosDec * cos(degToRad(LATITUDE)));

  if (cosH > 1 || cosH < -1) {
    Serial.println("WARN: Polar edge case - sun doesn't rise/set today");
    return -1;
  }

  double H = sunrise
    ? 360.0 - radToDeg(acos(cosH))
    : radToDeg(acos(cosH));

  H /= 15.0;

  double T = H + RA - (0.06571 * t) - 6.622;
  double UT = T - lngHour;
  
  while (UT < 0) UT += 24;
  while (UT >= 24) UT -= 24;

  return UT;
}

// ---------------- Calculate + Store Sun Times ----------------
bool calculateSunTimes() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) {
    Serial.println("ERROR: Cannot get local time for sun calculation");
    return false;
  }

  int dayOfYear = timeinfo.tm_yday + 1;

  Serial.printf("Calculating sun times for day %d of year...\n", dayOfYear);

  double sr = calcSunTime(dayOfYear, true);
  double ss = calcSunTime(dayOfYear, false);

  if (sr < 0 || ss < 0) {
    Serial.println("ERROR: Sun calculation failed (polar region?)");
    return false;
  }

  // IMPORTANT: calcSunTime returns UTC time, we need to convert to local time
  // Calculate timezone offset by comparing UTC and local time
  time_t now = time(nullptr);
  struct tm utcTime;
  struct tm localTime;
  gmtime_r(&now, &utcTime);
  localtime_r(&now, &localTime);
  
  // Calculate offset in hours
  int utcHour = utcTime.tm_hour;
  int localHour = localTime.tm_hour;
  double tzOffsetHours = localHour - utcHour;
  
  // Handle day wraparound
  if (tzOffsetHours > 12) tzOffsetHours -= 24;
  if (tzOffsetHours < -12) tzOffsetHours += 24;
  
  Serial.printf("Timezone offset: %.1f hours (UTC%+.1f)\n", tzOffsetHours, tzOffsetHours);
  
  // Apply timezone offset to convert UTC to local time
  sr += tzOffsetHours;
  ss += tzOffsetHours;
  
  // Handle day wraparound
  if (sr < 0) sr += 24;
  if (sr >= 24) sr -= 24;
  if (ss < 0) ss += 24;
  if (ss >= 24) ss -= 24;

  sunriseMin = int(sr * 60);
  sunsetMin  = int(ss * 60);
  
  // SANITY CHECK: Validate calculated values before storing
  if (sunriseMin < 0 || sunriseMin >= 1440 || sunsetMin < 0 || sunsetMin >= 1440) {
    Serial.printf("ERROR: Calculated times out of range - Sunrise: %d, Sunset: %d\n", sunriseMin, sunsetMin);
    return false;
  }
  
  if (abs(sunsetMin - sunriseMin) < 60) {
    Serial.println("ERROR: Sunrise and sunset too close together");
    return false;
  }
  
  // Values are valid - safe to store
  hasSunData = true;

  // Store to EEPROM with validation marker
  EEPROM.writeInt(ADDR_SUNRISE, sunriseMin);
  EEPROM.writeInt(ADDR_SUNSET, sunsetMin);
  EEPROM.writeBool(ADDR_VALID, true);
  EEPROM.writeByte(ADDR_VALID + 1, EEPROM_MAGIC);
  
  // Commit and verify
  bool commitSuccess = EEPROM.commit();
  
  if (!commitSuccess) {
    Serial.println("ERROR: EEPROM commit failed!");
    return false;
  }
  
  // Verify what was written
  delay(10);  // Give EEPROM time to settle
  int verifysunrise = EEPROM.readInt(ADDR_SUNRISE);
  int verifySunset = EEPROM.readInt(ADDR_SUNSET);
  byte verifyMagic = EEPROM.readByte(ADDR_VALID + 1);
  
  if (verifysunrise != sunriseMin || verifySunset != sunsetMin || verifyMagic != EEPROM_MAGIC) {
    Serial.println("ERROR: EEPROM verification failed!");
    Serial.printf("  Expected: SR=%d, SS=%d, Magic=0x%02X\n", sunriseMin, sunsetMin, EEPROM_MAGIC);
    Serial.printf("  Got:      SR=%d, SS=%d, Magic=0x%02X\n", verifysunrise, verifySunset, verifyMagic);
    return false;
  }

  Serial.printf("SUCCESS: Sunrise: %02d:%02d, Sunset: %02d:%02d (Local Time)\n", 
                sunriseMin/60, sunriseMin%60, sunsetMin/60, sunsetMin%60);
  Serial.println("EEPROM: Data stored and verified ✓");

  return true;
}

// ---------------- Relay Control ----------------
void setRelay(bool on) {
  // Only change relay if state actually changed (prevents unnecessary clicking)
  if (on == lastRelayState) {
    return;  // No change needed - silent return
  }
  
  // State is changing - update the physical relay
  if (RELAY_ACTIVE_LOW) {
    digitalWrite(RELAY_PIN, on ? LOW : HIGH);
  } else {
    digitalWrite(RELAY_PIN, on ? HIGH : LOW);
  }
  
  lastRelayState = on;
  Serial.printf("RELAY STATE CHANGE: %s\n", on ? "ON (Sign lit)" : "OFF (Sign dark)");
}

// ---------------- Status LED Control ----------------
void updateStatusLED() {
  static unsigned long lastBlink = 0;
  static bool ledState = false;
  unsigned long interval;

  switch (currentPattern) {
    case BLINK_SOLID:
      digitalWrite(STATUS_LED_PIN, HIGH);
      return;
    case BLINK_SLOW:
      interval = 1000;  // 1 second
      break;
    case BLINK_FAST:
      interval = 200;   // 200ms
      break;
    case BLINK_DOUBLE:
      interval = 100;
      break;
  }

  if (millis() - lastBlink >= interval) {
    ledState = !ledState;
    digitalWrite(STATUS_LED_PIN, ledState);
    lastBlink = millis();
  }
}

// ---------------- Manual Override Check ----------------
void checkManualOverride() {
  static unsigned long lastPress = 0;
  static bool lastButtonState = HIGH;
  
  bool buttonState = digitalRead(OVERRIDE_BUTTON_PIN);
  
  // Debounce: 50ms
  if (buttonState != lastButtonState && millis() - lastPress > 50) {
    if (buttonState == LOW) {  // Button pressed (assuming pull-up)
      manualOverride = !manualOverride;
      if (manualOverride) {
        overrideState = !overrideState;
        Serial.printf("MANUAL OVERRIDE: %s\n", overrideState ? "ON" : "OFF");
      } else {
        Serial.println("MANUAL OVERRIDE: Disabled, returning to auto mode");
      }
    }
    lastPress = millis();
  }
  lastButtonState = buttonState;
}

// ---------------- WiFi Connection (Multi-Network) ----------------
bool connectWiFi() {
  Serial.println("Scanning for available networks...");
  WiFi.mode(WIFI_STA);
  
  // Try each configured network in order
  for (int i = 0; i < numNetworks; i++) {
    Serial.printf("Trying network %d/%d: %s\n", 
                  i + 1, numNetworks, wifiNetworks[i].ssid);
    
    WiFi.begin(wifiNetworks[i].ssid, wifiNetworks[i].password);
    
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && 
           millis() - start < WIFI_TIMEOUT_MS) {
      delay(250);
      Serial.print(".");
    }
    Serial.println();
    
    if (WiFi.status() == WL_CONNECTED) {
      Serial.printf("✓ WiFi Connected to: %s\n", wifiNetworks[i].ssid);
      Serial.printf("  IP Address: %s\n", WiFi.localIP().toString().c_str());
      Serial.printf("  Signal Strength: %d dBm\n", WiFi.RSSI());
      return true;
    } else {
      Serial.printf("✗ Failed to connect to: %s\n", wifiNetworks[i].ssid);
      WiFi.disconnect();
      delay(100);
    }
  }
  
  // All networks failed
  Serial.println("ERROR: Could not connect to any configured network");
  Serial.println("Networks tried:");
  for (int i = 0; i < numNetworks; i++) {
    Serial.printf("  - %s\n", wifiNetworks[i].ssid);
  }
  return false;
}

// ---------------- Time Sync ----------------
bool syncTime() {
  Serial.println("Syncing time with NTP servers...");
  
  configTime(0, 0, "pool.ntp.org", "time.nist.gov", "time.google.com");
  setenv("TZ", TZ_INFO, 1);
  tzset();
  
  delay(NTP_SYNC_DELAY_MS);

  struct tm timeinfo;
  if (getLocalTime(&timeinfo)) {
    Serial.printf("Time synced: %04d-%02d-%02d %02d:%02d:%02d\n",
                  timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
                  timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    return true;
  } else {
    Serial.println("ERROR: Time sync failed");
    return false;
  }
}

// ---------------- Setup ----------------
void setup() {
  Serial.begin(115200);
  delay(100);
  
  Serial.println("\n\n=================================");
  Serial.println("Sunrise/Sunset Relay Controller");
  Serial.println("Version 2.2 STABLE");
  Serial.println("=================================\n");

  // Initialize hardware pins
  pinMode(RELAY_PIN, OUTPUT);
  pinMode(STATUS_LED_PIN, OUTPUT);
  pinMode(OVERRIDE_BUTTON_PIN, INPUT_PULLUP);
  Serial.println("Hardware initialized");

  // CRITICAL: Set relay OFF on boot (failsafe)
  setRelay(false);
  Serial.println("FAILSAFE: Relay set to OFF on boot");

  // Initialize EEPROM
  EEPROM.begin(EEPROM_SIZE);

  // Load stored sun times from EEPROM with validation
  bool eepromValid = false;
  
  if (EEPROM.readByte(ADDR_VALID + 1) == EEPROM_MAGIC) {
    // Magic number found - EEPROM has been initialized before
    int tempSunrise = EEPROM.readInt(ADDR_SUNRISE);
    int tempSunset  = EEPROM.readInt(ADDR_SUNSET);
    bool tempValid  = EEPROM.readBool(ADDR_VALID);
    
    // SANITY CHECKS: Validate the loaded data is reasonable
    bool sunriseValid = (tempSunrise >= 0 && tempSunrise < 1440);    // 0-1439 minutes (0:00-23:59)
    bool sunsetValid  = (tempSunset >= 0 && tempSunset < 1440);      // 0-1439 minutes (0:00-23:59)
    bool timesDistinct = (abs(tempSunset - tempSunrise) > 60);       // At least 1 hour apart
    bool sunriseReasonable = (tempSunrise >= 240 && tempSunrise <= 600); // 4:00 AM - 10:00 AM
    bool sunsetReasonable = (tempSunset >= 900 && tempSunset <= 1260);   // 3:00 PM - 9:00 PM
    
    if (sunriseValid && sunsetValid && timesDistinct && sunriseReasonable && sunsetReasonable && tempValid) {
      // All validation passed - use stored values
      sunriseMin = tempSunrise;
      sunsetMin  = tempSunset;
      hasSunData = true;
      eepromValid = true;
      Serial.println("EEPROM validation: PASSED");
      Serial.printf("Loaded stored times - Sunrise: %02d:%02d, Sunset: %02d:%02d\n", 
                    sunriseMin/60, sunriseMin%60, sunsetMin/60, sunsetMin%60);
    } else {
      // Validation failed - data is corrupted or unreasonable
      Serial.println("EEPROM validation: FAILED");
      if (!sunriseValid) Serial.printf("  Sunrise out of range: %d minutes\n", tempSunrise);
      if (!sunsetValid) Serial.printf("  Sunset out of range: %d minutes\n", tempSunset);
      if (!timesDistinct) Serial.println("  Sunrise/sunset too close together");
      if (!sunriseReasonable) Serial.printf("  Sunrise unreasonable for this latitude: %02d:%02d\n", tempSunrise/60, tempSunrise%60);
      if (!sunsetReasonable) Serial.printf("  Sunset unreasonable for this latitude: %02d:%02d\n", tempSunset/60, tempSunset%60);
      
      sunriseMin = -1;
      sunsetMin = -1;
      hasSunData = false;
    }
  } else {
    // No magic number - first boot or corrupted EEPROM
    Serial.println("EEPROM: No valid data found (first boot or corrupted)");
    sunriseMin = -1;
    sunsetMin = -1;
    hasSunData = false;
  }

  if (hasSunData && eepromValid) {
    currentPattern = BLINK_SLOW;
  } else {
    Serial.println("WARN: No valid stored sun data - will fetch from NTP");
    currentPattern = BLINK_FAST;
  }

  // Attempt WiFi connection
  if (connectWiFi()) {
    if (syncTime()) {
      if (calculateSunTimes()) {
        currentPattern = BLINK_SOLID;
        Serial.println("SUCCESS: Full initialization complete");
      }
    }
  }

  if (!hasSunData) {
    Serial.println("\n!!! WARNING: No sunrise/sunset data available !!!");
    Serial.println("!!! Sign will remain OFF until data is acquired !!!\n");
  }

  Serial.println("\nEntering main loop...\n");
  lastValidTimeCheck = millis();
}

// ---------------- Main Loop ----------------
void loop() {
  // Update status LED
  updateStatusLED();

  // Check manual override button
  checkManualOverride();

  // Get current time
  struct tm timeinfo;
  bool timeValid = getLocalTime(&timeinfo);

  if (!timeValid) {
    Serial.println("ERROR: Cannot get local time");
    
    // FAILSAFE: If time has been invalid for too long, turn OFF
    if (millis() - lastValidTimeCheck > TIME_VALID_THRESHOLD_MS) {
      Serial.println("FAILSAFE: Time invalid for >1 hour, turning relay OFF");
      setRelay(false);
      currentPattern = BLINK_DOUBLE;
    }
    
    delay(10000);  // Wait 10 seconds before retry
    return;
  }

  // Update last valid time check
  lastValidTimeCheck = millis();

  // Calculate current time in minutes since midnight
  int nowMin = timeinfo.tm_hour * 60 + timeinfo.tm_min;

  // Determine if it's nighttime
  bool isNight = false;
  if (hasSunData) {
    // Handle sunset-to-sunrise window (may cross midnight)
    isNight = (nowMin >= sunsetMin || nowMin < sunriseMin);
  } else {
    // No sun data - failsafe to OFF
    isNight = false;
  }

  // Apply manual override if active
  bool relayState;
  if (manualOverride) {
    relayState = overrideState;
  } else {
    relayState = isNight;
  }

  // Control relay (only changes if state actually changed)
  setRelay(relayState);

  // Log status every loop iteration
  Serial.printf("[%02d:%02d:%02d] Now: %04d min | Sunrise: %04d | Sunset: %04d | Night: %s | Relay: %s%s\n",
                timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec,
                nowMin, sunriseMin, sunsetMin,
                isNight ? "YES" : "NO",
                relayState ? "ON" : "OFF",
                manualOverride ? " (MANUAL)" : "");

  // Recalculate sun times once per day at 00:05
  if (timeinfo.tm_hour == 0 && timeinfo.tm_min == 5) {
    if (!midnightRecalcDone) {
      Serial.println("\n--- Midnight recalculation triggered ---");
      
      if (WiFi.status() != WL_CONNECTED) {
        Serial.println("WiFi disconnected, attempting reconnection...");
        connectWiFi();
      }
      
      if (WiFi.status() == WL_CONNECTED) {
        syncTime();
        calculateSunTimes();
      } else {
        Serial.println("WARN: Cannot recalculate - no WiFi connection");
      }
      
      midnightRecalcDone = true;
      Serial.println("--- Recalculation complete ---\n");
    }
  } else if (timeinfo.tm_hour != 0) {
    // Reset flag when we're past midnight hour
    midnightRecalcDone = false;
  }

  // Wait before next check
  delay(LOOP_INTERVAL_MS);
}
