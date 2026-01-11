/*
 * credentials.h - Multi-Network WiFi Configuration
 * 
 * IMPORTANT: 
 * 1. Fill in your actual WiFi credentials below
 * 2. Add this file to your .gitignore
 * 3. NEVER commit this file to version control
 * 
 * The ESP32 will try each network in order until one connects.
 * You can add up to 5 networks (or more if needed).
 */

#ifndef CREDENTIALS_H
#define CREDENTIALS_H

// WiFi Network Structure
struct WiFiNetwork {
  const char* ssid;
  const char* password;
};

// ═══════════════════════════════════════════════════════════
//           ADD YOUR WIFI NETWORKS BELOW
// ═══════════════════════════════════════════════════════════
// Networks are tried in the order listed.
// Put your most common network first for fastest connection.

const WiFiNetwork wifiNetworks[] = {
  // Network 1: Home/Primary Location
  {"styleme", "2016olivia"},
  
  // Network 2: Store/Office Location
  {"SecretStory", "oftheswan"},
  
  // Network 3: Mobile Hotspot/Testing
  {"Kai Zhou's iPhone", "HelloHello"},
  
  // Network 4: Add more if needed (don't forget comma above!)
  {"AA Member", "IWillOnlyUseMyPowersForGood!"},
  
  // Network 5: Backup network
  {"MGHAIR", "123123aa"}
};

// Automatically count the number of networks
const int numNetworks = sizeof(wifiNetworks) / sizeof(wifiNetworks[0]);

#endif // CREDENTIALS_H

/*
 * TIPS:
 * ─────
 * • SSID is case-sensitive: "MyWiFi" ≠ "mywifi"
 * • Passwords are also case-sensitive
 * • Use 2.4GHz networks (ESP32 doesn't support 5GHz)
 * • Don't forget commas between networks (except the last one)
 * • You can have 1 to 5+ networks
 * 
 * EXAMPLES:
 * ─────────
 * Single network:
 *   const WiFiNetwork wifiNetworks[] = {
 *     {"MyWiFi", "MyPassword"}
 *   };
 * 
 * Two networks:
 *   const WiFiNetwork wifiNetworks[] = {
 *     {"HomeWiFi", "password123"},
 *     {"WorkWiFi", "password456"}
 *   };
 * 
 * Three networks with comments:
 *   const WiFiNetwork wifiNetworks[] = {
 *     {"Home", "home_pass"},        // Primary location
 *     {"Store", "store_pass"},      // Business location
 *     {"iPhone", "hotspot_pass"}    // Mobile backup
 *   };
 */