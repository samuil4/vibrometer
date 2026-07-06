/*
  ESP8266 Vibration Meter with Web UI (live chart)
  - Hardware: LoLin NodeMCU V3 (ESP8266) + piezo on A0 (with protection resistor/divider)
  - Burst-samples at 1 kHz, detects dominant frequency + RMS acceleration (g) and velocity (mm/s)
  - Serves a webpage at / with live graph (Chart.js) and JSON endpoint /data
*/

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <math.h>

// ----- Vibration analysis configuration -----
#define SAMPLE_RATE_HZ     1000
#define SAMPLE_COUNT       512
#define ANALYSIS_INTERVAL_MS 600

// Frequency scan range (Hz); freq_valid when peak falls in target band (22-36 Hz)
#define FREQ_SCAN_MIN      18.0f
#define FREQ_SCAN_MAX      40.0f
#define FREQ_SCAN_STEP     1.0f
#define FREQ_REPORT_MIN    22.0f
#define FREQ_REPORT_MAX    36.0f

// Minimum RMS (ADC counts) before reporting frequency/amplitude
#define MIN_RMS_ADC        3.0f

// NodeMCU A0: 0-1.0 V, 10-bit ADC. CALIBRATE MV_PER_G against a known vibration source.
const float ADC_VREF  = 1.0f;
const float ADC_MAX   = 1023.0f;
const float MV_PER_G  = 80.0f;

struct VibReading {
  float rms_g;
  float peak_g;
  float frequency_hz;
  float velocity_mm_s;
  float adc_rms;
  bool  freq_valid;
};

VibReading latest = {0, 0, 0, 0, 0, false};

static uint16_t sampleBuffer[SAMPLE_COUNT];
static int16_t  acBuffer[SAMPLE_COUNT];

unsigned long lastAnalysisMs = 0;

// ----- WiFi Networks Configuration -----
struct WiFiNetwork {
  const char* ssid;
  const char* password;
};

const WiFiNetwork wifiNetworks[] = {
  {"samurai-realm-4_IoT", "KqfuyVYPqJ"},
  {"samurai-realm-3d", "p23t-bwsq"},
  {"pop", "12345678"},
};

const int wifiNetworkCount = sizeof(wifiNetworks) / sizeof(wifiNetworks[0]);
// ------------------------------------------------------

ESP8266WebServer server(80);
#define LED_PIN 2

float adcCountsToG(float adcCounts) {
  float volts = adcCounts * (ADC_VREF / ADC_MAX);
  return (volts * 1000.0f) / MV_PER_G;
}

void captureSamples() {
  const unsigned long periodUs = 1000000UL / SAMPLE_RATE_HZ;
  unsigned long nextUs = micros();

  for (int i = 0; i < SAMPLE_COUNT; i++) {
    sampleBuffer[i] = analogRead(A0);
    nextUs += periodUs;
    while ((long)(micros() - nextUs) < 0) {
      yield();
    }
  }
}

float goertzelMagnitude(const int16_t* ac, int n, float freqHz) {
  float k = floorf(0.5f + ((float)n * freqHz / (float)SAMPLE_RATE_HZ));
  float omega = (2.0f * PI / (float)n) * k;
  float coeff = 2.0f * cosf(omega);
  float q0 = 0.0f;
  float q1 = 0.0f;
  float q2 = 0.0f;

  for (int i = 0; i < n; i++) {
    q0 = coeff * q1 - q2 + (float)ac[i];
    q2 = q1;
    q1 = q0;
  }

  float cosine = cosf(omega);
  float sine = sinf(omega);
  float real = q1 - q2 * cosine;
  float imag = q2 * sine;
  return sqrtf(real * real + imag * imag);
}

void analyzeVibration() {
  captureSamples();

  float sum = 0.0f;
  for (int i = 0; i < SAMPLE_COUNT; i++) {
    sum += (float)sampleBuffer[i];
  }
  float mean = sum / (float)SAMPLE_COUNT;

  float sumSq = 0.0f;
  int peakAdc = 0;
  for (int i = 0; i < SAMPLE_COUNT; i++) {
    int ac = (int)sampleBuffer[i] - (int)mean;
    acBuffer[i] = (int16_t)ac;
    sumSq += (float)ac * (float)ac;
    int absAc = abs(ac);
    if (absAc > peakAdc) peakAdc = absAc;
  }

  float rmsAdc = sqrtf(sumSq / (float)SAMPLE_COUNT);

  latest.adc_rms = rmsAdc;
  latest.rms_g = adcCountsToG(rmsAdc);
  latest.peak_g = adcCountsToG((float)peakAdc);
  latest.freq_valid = false;
  latest.frequency_hz = 0.0f;
  latest.velocity_mm_s = 0.0f;

  if (rmsAdc < MIN_RMS_ADC) {
    return;
  }

  float bestMag = 0.0f;
  float bestFreq = 0.0f;

  for (float f = FREQ_SCAN_MIN; f <= FREQ_SCAN_MAX; f += FREQ_SCAN_STEP) {
    float mag = goertzelMagnitude(acBuffer, SAMPLE_COUNT, f);
    if (mag > bestMag) {
      bestMag = mag;
      bestFreq = f;
    }
  }

  if (bestFreq > 0.0f) {
    latest.frequency_hz = bestFreq;
    latest.freq_valid =
      (bestFreq >= FREQ_REPORT_MIN && bestFreq <= FREQ_REPORT_MAX);
    latest.velocity_mm_s =
      (latest.rms_g * 9.81f * 1000.0f) / (2.0f * PI * bestFreq);
  }

  Serial.printf("rms=%.3fg peak=%.3fg freq=%.1fHz vel=%.2fmm/s valid=%d\n",
    latest.rms_g, latest.peak_g, latest.frequency_hz,
    latest.velocity_mm_s, latest.freq_valid);
}

void handleRoot(){
  server.sendHeader("Content-Type", "text/html", true);

  server.sendContent(F("<!doctype html>\n"));
  server.sendContent(F("<html lang=\"en\">\n"));
  server.sendContent(F("<head>\n"));
  server.sendContent(F("  <meta charset=\"utf-8\" />\n"));
  server.sendContent(F("  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1\" />\n"));
  server.sendContent(F("  <title>Vibration Meter</title>\n"));
  server.sendContent(F("  <script src=\"https://cdn.jsdelivr.net/npm/chart.js\"></script>\n"));

  server.sendContent(F("  <style>\n"));
  server.sendContent(F("    *{box-sizing:border-box;margin:0;padding:0}\n"));
  server.sendContent(F("    html,body{height:100%;overflow:hidden}\n"));
  server.sendContent(F("    body{font-family:system-ui,Arial;display:flex;flex-direction:column;padding:8px;gap:6px}\n"));
  server.sendContent(F("    h1{font-size:18px;flex-shrink:0}\n"));
  server.sendContent(F("    #info{font-size:12px;flex-shrink:0;color:#444}\n"));
  server.sendContent(F("    #latest{flex-shrink:0;font-size:12px;line-height:1.5}\n"));
  server.sendContent(F("    #controls{display:flex;flex-wrap:wrap;gap:6px;align-items:center;flex-shrink:0;font-size:14px}\n"));
  server.sendContent(F("    #controls input{width:70px}\n"));
  server.sendContent(F("    #chart-container{flex:1;min-height:0;position:relative}\n"));
  server.sendContent(F("    canvas{max-width:100%;max-height:100%}\n"));
  server.sendContent(F("    .out-of-band{color:#b45309;font-style:italic}\n"));
  server.sendContent(F("  </style>\n"));
  server.sendContent(F("</head>\n"));

  server.sendContent(F("<body>\n"));
  server.sendContent(F("  <h1>ESP8266 Vibration Meter</h1>\n"));
  server.sendContent(F("  <div id=\"latest\">\n"));
  server.sendContent(F("    RMS: <span id=\"rmsValue\">-</span> g &nbsp;|&nbsp;\n"));
  server.sendContent(F("    Peak: <span id=\"peakValue\">-</span> g &nbsp;|&nbsp;\n"));
  server.sendContent(F("    Freq: <span id=\"freqValue\">-</span> Hz &nbsp;|&nbsp;\n"));
  server.sendContent(F("    Vel: <span id=\"velValue\">-</span> mm/s<br>\n"));
  server.sendContent(F("    Max RMS: <span id=\"maxValue\">-</span> g\n"));
  server.sendContent(F("    <button id=\"resetMax\" style=\"font-size:10px;padding:2px 6px\">Reset</button>\n"));
  server.sendContent(F("  </div>\n"));
  server.sendContent(F("  <div id=\"info\">IP: <span id=\"ip\">-</span> &middot; Target band 22&ndash;36 Hz &middot; <span class=\"out-of-band\">*</span> = outside band &middot; 1 kHz burst sampling</div>\n"));
  server.sendContent(F("  <div id=\"controls\">\n"));
  server.sendContent(F("    <label>Poll (ms): <input id=\"interval\" type=\"number\" value=\"300\" min=\"100\" step=\"50\"></label>\n"));
  server.sendContent(F("    <label>Threshold (g): <input id=\"threshold\" type=\"number\" value=\"0.05\" min=\"0\" step=\"0.01\"></label>\n"));
  server.sendContent(F("    <label>Y-axis Max (g): <input id=\"yMax\" type=\"number\" value=\"1\" min=\"0.1\" step=\"0.1\"></label>\n"));
  server.sendContent(F("    <button id=\"apply\">Apply</button>\n"));
  server.sendContent(F("    <span id=\"status\"></span>\n"));
  server.sendContent(F("  </div>\n"));
  server.sendContent(F("  <div id=\"chart-container\"><canvas id=\"chart\"></canvas></div>\n"));

  server.sendContent(F("\n<script>\n"));
  server.sendContent(F("const ctx = document.getElementById('chart').getContext('2d');\n"));
  server.sendContent(F("const MAX_POINTS = 120;\n"));
  server.sendContent(F("let data = Array(MAX_POINTS).fill(0);\n"));
  server.sendContent(F("let yAxisMax = 1;\n"));
  server.sendContent(F("const chart = new Chart(ctx, {\n"));
  server.sendContent(F("  type: 'line',\n"));
  server.sendContent(F("  data: {\n"));
  server.sendContent(F("    labels: Array.from({length: MAX_POINTS}, () => ''),\n"));
  server.sendContent(F("    datasets: [{\n"));
  server.sendContent(F("      label: 'RMS acceleration (g)',\n"));
  server.sendContent(F("      data: data,\n"));
  server.sendContent(F("      fill: false,\n"));
  server.sendContent(F("      tension: 0.2,\n"));
  server.sendContent(F("      pointRadius: 0\n"));
  server.sendContent(F("    }]\n"));
  server.sendContent(F("  },\n"));
  server.sendContent(F("  options: {\n"));
  server.sendContent(F("    animation: false,\n"));
  server.sendContent(F("    responsive: true,\n"));
  server.sendContent(F("    maintainAspectRatio: false,\n"));
  server.sendContent(F("    scales: { y: { min: 0, max: yAxisMax } }\n"));
  server.sendContent(F("  }\n"));
  server.sendContent(F("});\n"));

  server.sendContent(F("\nlet pollInterval = 300;\n"));
  server.sendContent(F("let threshold = 0.05;\n"));
  server.sendContent(F("let maxRmsG = -1;\n"));
  server.sendContent(F("let timer = null;\n"));
  server.sendContent(F("let errorCount = 0;\n"));

  server.sendContent(F("\nfunction fmt(v, d) { return Number(v).toFixed(d); }\n"));

  server.sendContent(F("\nasync function fetchData() {\n"));
  server.sendContent(F("  try {\n"));
  server.sendContent(F("    const res = await fetch('/data');\n"));
  server.sendContent(F("    if (!res.ok) throw new Error('Network response not ok');\n"));
  server.sendContent(F("    const j = await res.json();\n"));
  server.sendContent(F("    const rms = Number(j.rms_g);\n"));
  server.sendContent(F("    if (isNaN(rms)) throw new Error('Invalid data received');\n"));
  server.sendContent(F("    updateChart(rms);\n"));
  server.sendContent(F("    document.getElementById('rmsValue').innerText = fmt(rms, 3);\n"));
  server.sendContent(F("    document.getElementById('peakValue').innerText = fmt(j.peak_g, 3);\n"));
  server.sendContent(F("    const freqEl = document.getElementById('freqValue');\n"));
  server.sendContent(F("    const velEl = document.getElementById('velValue');\n"));
  server.sendContent(F("    if (Number(j.frequency_hz) > 0) {\n"));
  server.sendContent(F("      const ob = !j.freq_valid;\n"));
  server.sendContent(F("      freqEl.innerText = fmt(j.frequency_hz, 1) + (ob ? ' *' : '');\n"));
  server.sendContent(F("      velEl.innerText = fmt(j.velocity_mm_s, 2) + (ob ? ' *' : '');\n"));
  server.sendContent(F("      freqEl.className = ob ? 'out-of-band' : '';\n"));
  server.sendContent(F("      velEl.className = ob ? 'out-of-band' : '';\n"));
  server.sendContent(F("    } else {\n"));
  server.sendContent(F("      freqEl.innerText = '-';\n"));
  server.sendContent(F("      velEl.innerText = '-';\n"));
  server.sendContent(F("      freqEl.className = '';\n"));
  server.sendContent(F("      velEl.className = '';\n"));
  server.sendContent(F("    }\n"));
  server.sendContent(F("    if (rms > maxRmsG) {\n"));
  server.sendContent(F("      maxRmsG = rms;\n"));
  server.sendContent(F("      document.getElementById('maxValue').innerText = fmt(maxRmsG, 3);\n"));
  server.sendContent(F("    }\n"));
  server.sendContent(F("    checkThreshold(rms, j);\n"));
  server.sendContent(F("    errorCount = 0;\n"));
  server.sendContent(F("  } catch (e) {\n"));
  server.sendContent(F("    document.getElementById('status').innerText = 'Error: ' + e.message;\n"));
  server.sendContent(F("    errorCount = (errorCount || 0) + 1;\n"));
  server.sendContent(F("    if (errorCount >= 5) {\n"));
  server.sendContent(F("      clearInterval(timer);\n"));
  server.sendContent(F("      document.getElementById('status').innerText = 'Connection lost. Refresh page.';\n"));
  server.sendContent(F("    }\n"));
  server.sendContent(F("  }\n"));
  server.sendContent(F("}\n"));

  server.sendContent(F("\nfunction updateChart(value) {\n"));
  server.sendContent(F("  chart.data.datasets[0].data.push(value);\n"));
  server.sendContent(F("  if (chart.data.datasets[0].data.length > MAX_POINTS) chart.data.datasets[0].data.shift();\n"));
  server.sendContent(F("  chart.update('none');\n"));
  server.sendContent(F("}\n"));

  server.sendContent(F("\nfunction checkThreshold(rms, j) {\n"));
  server.sendContent(F("  const s = document.getElementById('status');\n"));
  server.sendContent(F("  if (rms >= threshold) {\n"));
  server.sendContent(F("  let msg = 'Vibration! ' + fmt(rms, 3) + ' g';\n"));
  server.sendContent(F("    if (Number(j.frequency_hz) > 0) {\n"));
  server.sendContent(F("      msg += ' @ ' + fmt(j.frequency_hz, 1) + ' Hz';\n"));
  server.sendContent(F("      if (!j.freq_valid) msg += ' (out of band)';\n"));
  server.sendContent(F("    }\n"));
  server.sendContent(F("    s.innerText = msg;\n"));
  server.sendContent(F("  } else {\n"));
  server.sendContent(F("    s.innerText = '';\n"));
  server.sendContent(F("  }\n"));
  server.sendContent(F("}\n"));

  server.sendContent(F("\nfunction startPolling() {\n"));
  server.sendContent(F("  if (timer) clearInterval(timer);\n"));
  server.sendContent(F("  timer = setInterval(fetchData, pollInterval);\n"));
  server.sendContent(F("}\n"));

  server.sendContent(F("\nfunction updateYAxisMax(maxValue) {\n"));
  server.sendContent(F("  yAxisMax = Math.max(0.1, maxValue);\n"));
  server.sendContent(F("  chart.options.scales.y.max = yAxisMax;\n"));
  server.sendContent(F("  chart.update('none');\n"));
  server.sendContent(F("}\n"));

  server.sendContent(F("\ndocument.getElementById('apply').addEventListener('click', () => {\n"));
  server.sendContent(F("  pollInterval = Math.max(100, Number(document.getElementById('interval').value) || 300);\n"));
  server.sendContent(F("  threshold = Number(document.getElementById('threshold').value) || 0.05;\n"));
  server.sendContent(F("  updateYAxisMax(Number(document.getElementById('yMax').value) || 1);\n"));
  server.sendContent(F("  startPolling();\n"));
  server.sendContent(F("});\n"));

  server.sendContent(F("\ndocument.getElementById('resetMax').addEventListener('click', () => {\n"));
  server.sendContent(F("  maxRmsG = -1;\n"));
  server.sendContent(F("  document.getElementById('maxValue').innerText = '-';\n"));
  server.sendContent(F("});\n"));

  server.sendContent(F("\nfetch('/whoami').then(r=>r.text()).then(t=>{document.getElementById('ip').innerText = t}).catch(()=>{});\n"));
  server.sendContent(F("startPolling();\n"));
  server.sendContent(F("</script>\n"));
  server.sendContent(F("</body>\n"));
  server.sendContent(F("</html>\n"));

  server.sendContent("");
}

void handleData(){
  digitalWrite(LED_PIN, HIGH);

  String json = "{";
  json += "\"value\":" + String(latest.rms_g, 4);
  json += ",\"rms_g\":" + String(latest.rms_g, 4);
  json += ",\"peak_g\":" + String(latest.peak_g, 4);
  json += ",\"frequency_hz\":" + String(latest.frequency_hz, 1);
  json += ",\"velocity_mm_s\":" + String(latest.velocity_mm_s, 2);
  json += ",\"adc_rms\":" + String(latest.adc_rms, 1);
  json += ",\"freq_valid\":" + String(latest.freq_valid ? "true" : "false");
  json += "}";

  server.send(200, "application/json", json);
  digitalWrite(LED_PIN, LOW);
}

void handleWhoami(){
  server.send(200, "text/plain", WiFi.localIP().toString());
}

void setup(){
  Serial.begin(115200);
  delay(10);
  Serial.println();
  Serial.println("Vibration meter starting...");

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  WiFi.mode(WIFI_STA);
  bool connected = false;

  for (int i = 0; i < wifiNetworkCount; i++) {
    Serial.print("Connecting to: ");
    Serial.println(wifiNetworks[i].ssid);

    WiFi.begin(wifiNetworks[i].ssid, wifiNetworks[i].password);
    unsigned long start = millis();

    while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
      delay(250);
      Serial.print('.');
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.println();
      Serial.print("Connected! IP: ");
      Serial.println(WiFi.localIP());
      connected = true;
      break;
    }

    Serial.println();
    Serial.println("Failed, trying next network...");
    WiFi.disconnect();
    delay(500);
  }

  if (!connected) {
    Serial.println("No WiFi — starting AP mode.");
    WiFi.softAP("ESP_Vib_Debug");
    Serial.print("AP IP: ");
    Serial.println(WiFi.softAPIP());
  }

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/whoami", handleWhoami);
  server.begin();
  Serial.println("HTTP server started");

  analyzeVibration();
  lastAnalysisMs = millis();
}

void loop(){
  server.handleClient();

  if (millis() - lastAnalysisMs >= ANALYSIS_INTERVAL_MS) {
    lastAnalysisMs = millis();
    analyzeVibration();
  }
}
