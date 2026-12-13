#include <TFT_eSPI.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

TFT_eSPI tft = TFT_eSPI();

// Netwerk instellingen
const char* ssid = "OBDSniffer";
const char* password = "";
const char* serverIp = "192.168.4.1";
const char* configUrl = "/monitor.html";
const char* dataUrl   = "/get-value";

// Dynamische variabelen (worden gevuld via de redirect)
String gaugeLabel = "Temperatuur";
float gaugeMin = -48;   // Wordt overschreven door 'min' uit URL
float gaugeMax = 200;  // Wordt overschreven door 'max' uit URL
int gaugeInterval = 500; // Wordt overschreven door 'ms' uit URL

bool configLoaded = false;

// Layout (CYD Landscape)
int centerX = 160;
int centerY = 140;
int radius = 100;

#define MINT_GREEN 0x0699 
#define DARK_GREY  0x2104  
#define BG_COLOR   0x0000

void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1); 
  tft.fillScreen(BG_COLOR);

  tft.setTextColor(TFT_WHITE);
  tft.drawString("Verbinden met WiFi...", 20, 20);
  
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false); // power-save can make a SoftAP drop later requests
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) { delay(500); }

  // Stap 1: Haal configuratie op via de server redirect
  configLoaded = fetchConfigViaRedirect();

  tft.fillScreen(BG_COLOR);
  drawStaticGauge();
}

void loop() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!configLoaded) {
      // retry until the server gave us a config redirect
      configLoaded = fetchConfigViaRedirect();
      if (configLoaded) {
        tft.fillScreen(BG_COLOR);
        drawStaticGauge();
      }
    }
    fetchAndDisplayData();
  } else {
    WiFi.reconnect();
    updateGauge(0, false);
  }
  delay(gaugeInterval); // Gebruikt de 'ms' waarde van de server
}
// Short timeouts, no keep-alive: every request gets a fresh connection
void setupHttp(HTTPClient &http) {
  http.setReuse(false);
  http.setConnectTimeout(2000);
  http.setTimeout(2000);
  http.addHeader("Connection", "close");
}
String getUrl(const char* page) {
  String url = "http://";
  return url + String(serverIp) + String(page);
}
bool fetchConfigViaRedirect() {
  HTTPClient http;

  // We beginnen bij de hoofdpagina
  http.begin(getUrl(configUrl));
  setupHttp(http);
  
  // We volgen de redirect NIET automatisch om fout -5 te voorkomen
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS); 

  int httpCode = http.GET();
  String finalUrl = "";

  // 301 (Moved Permanently) of 302 (Found/Redirect)
  if (httpCode == 301 || httpCode == 302) {
    finalUrl = http.getLocation(); 
  } 
  else if (httpCode == 200) {
    // Soms stuurt de server de content direct als de URL al klopt
    finalUrl = configUrl; 
  }
  Serial.println("final URL: " + finalUrl);
  
  http.end(); // Sluit de eerste sessie netjes af

  // Als we een URL hebben, parse deze dan
  if (finalUrl.length() > 0) {
    parseConfigFromUrl(finalUrl);
    return true;
  }
  Serial.printf("Fout bij ophalen config. Code: %d\n", httpCode);
  return false;
}

void parseConfigFromUrl(String url) {
  // We zoeken de posities van de parameters die je server meestuurt:
  // ?label=...&max=...&min=...&ms=...
  
  auto getParam = [&](String key) -> String {
    int start = url.indexOf(key + "=");
    if (start == -1) return ""; // Parameter niet gevonden
    
    start += key.length() + 1; // Spring over "sleutel=" heen
    int end = url.indexOf("&", start); // Zoek het einde van de waarde (volgende parameter)
    
    if (end == -1) {
      return url.substring(start); // Laatste parameter in de rij
    } else {
      return url.substring(start, end); // Parameter ergens in het midden
    }
  };

  // 1. Haal de waarden op
  String rawLabel = getParam("label");
  String rawMax   = getParam("max");
  String rawMin   = getParam("min");
  String rawMs    = getParam("ms");

  // 2. Verwerk en converteer de waarden
  if (rawLabel != "") {
    gaugeLabel = rawLabel;
    gaugeLabel.replace("%20", " "); // Vertaal URL-spaties naar echte spaties
  }
  
  if (rawMax != "") gaugeMax = rawMax.toFloat();
  if (rawMin != "") gaugeMin = rawMin.toFloat();
  
  if (rawMs != "") {
    gaugeInterval = rawMs.toInt();
    if (gaugeInterval < 50) gaugeInterval = 500; // Veiligheidsmarge voor de ESP32
  }

  // Debugging naar de Seriële Monitor
  Serial.println("--- Nieuwe Configuratie ---");
  Serial.print("Label: "); Serial.println(gaugeLabel);
  Serial.print("Min: ");   Serial.println(gaugeMin);
  Serial.print("Max: ");   Serial.println(gaugeMax);
  Serial.print("Interval: "); Serial.println(gaugeInterval);
}
void fetchAndDisplayData() {
  HTTPClient http;
  http.begin(getUrl(dataUrl));
  setupHttp(http);
  int httpCode = http.GET();
  if (httpCode == HTTP_CODE_OK) {
    String payload = http.getString();
    StaticJsonDocument<200> doc;
    deserializeJson(doc, payload);

    // Werkt voor {"waarde": 50} of simpelweg het getal
    float val = doc["waarde"] | doc.as<float>(); 
    updateGauge(val, true);
  } else {
    updateGauge(0, false);
  }
  http.end();
}

void drawStaticGauge() {
  tft.drawArc(centerX, centerY, radius, radius-15, 35, 300, DARK_GREY, BG_COLOR, true);
  
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_LIGHTGREY);
  tft.setTextSize(2);
  tft.drawString(gaugeLabel, centerX, centerY + 45);
}

void updateGauge(float val, bool online) {
  // 1. Wis tekstgebied (voorkomt ghosting/streepjes)
  tft.fillRect(centerX - 70, centerY - 45, 140, 80, BG_COLOR);

  // 2. Bereken hoek op basis van dynamische min/max
  float percentage = (val - gaugeMin) / (gaugeMax - gaugeMin);
  percentage = constrain(percentage, 0, 1);
  int endAngle = 35 + (int)(percentage * (300 - 35));

  // 3. Teken boog (wis oude deel met achtergrondkleur)
  tft.drawArc(centerX, centerY, radius, radius-15, 35, 300, DARK_GREY, BG_COLOR, true);
  tft.drawArc(centerX, centerY, radius, radius-15, 35, endAngle, MINT_GREEN, BG_COLOR, true);

  // 4. Tekst waarde
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE);
  tft.setTextSize(4);
  
  char buf[16];
  if (isnan(val) || isinf(val)) val = 0;
  val = constrain(val, -99999.0f, 99999.0f);
  snprintf(buf, sizeof(buf), "%3d", (int)val);
  tft.drawString(buf, centerX, centerY - 10);

  // Status dot
  tft.setTextSize(1);
  tft.setTextColor(online ? MINT_GREEN : TFT_RED);
  tft.drawString(online ? "● LIVE" : "● OFFLINE", centerX, centerY + 70);
}