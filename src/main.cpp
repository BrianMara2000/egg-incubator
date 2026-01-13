// #include <Arduino.h>
// #define RELAY_PIN 23

// void setup() {
//   // To keep the relay OFF at startup
//   // pinMode(RELAY_PIN, INPUT); 
//    pinMode(RELAY_PIN, OUTPUT);
// }

// void loop() {
//   digitalWrite(RELAY_PIN, LOW);  // Try this for ON
//   delay(1000);
//   digitalWrite(RELAY_PIN, HIGH); // Try this for OFF
//   delay(1000);
//   // Turn Relay ON
//   // pinMode(RELAY_PIN, OUTPUT);
//   // digitalWrite(RELAY_PIN, LOW);
//   // delay(5000);

//   // // Turn Relay OFF
//   // pinMode(RELAY_PIN, INPUT); // Sets pin to high-impedance (floats to 5V)
//   // delay(5000);
// }



/* ESP32 Incubator Controller
   - DHT11 sensor
   - 16x2 I2C LCD
   - 4x4 Keypad (Option C main + Option A menu)
   - Single relay (heater + fan)
   - Buzzer
   - Preferences (EEPROM) saving
   - NTP time sync for egg-turn reminders at 08:00,12:00,16:00,20:00
*/

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Keypad.h>
#include <DHT.h>
#include <WiFi.h>
#include "time.h"
#include <Preferences.h>

// ====== USER CONFIG ======
const char *WIFI_SSID = "TP-Link_C798";
const char *WIFI_PASS = "32212372";    
// timezone offset seconds for Manila +8
const long gmtOffset_sec = 8 * 3600;
const int daylightOffset_sec = 0;
// ==========================

#define DHTPIN 4
#define DHTTYPE DHT11
#define RELAY_PIN 23
#define BUZZER_PIN 19
#define THERMISTOR_PIN 34

#define RELAY_ON  LOW
#define RELAY_OFF HIGH

// Thermistor constants (very common values)
#define SERIES_RESISTOR 10000.0   // 10kΩ
#define NOMINAL_RESISTANCE 10000.0 // 10kΩ at 25°C
#define NOMINAL_TEMPERATURE 25.0   // °C
#define BETA_COEFFICIENT 3950.0

DHT dht(DHTPIN, DHTTYPE);
LiquidCrystal_I2C lcd(0x27, 16, 2);

// Keypad config
const byte ROWS = 4, COLS = 4;
char keys[ROWS][COLS] = {
    {'1', '2', '3', 'A'},
    {'4', '5', '6', 'B'},
    {'7', '8', '9', '-'},
    {'.', '0', '#', 'D'}};
byte rowPins[ROWS] = {13, 12, 14, 27};
byte colPins[COLS] = {26, 25, 33, 32};
Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

// Preferences for persistent storage
Preferences prefs;

// Control / thresholds (defaults)
float tempOn = 37.0;  // when temp <= tempOn -> relay ON
float tempOff = 37.8; // when temp >= tempOff -> relay OFF
float humOn = 45.0;   // calibration only
float humOff = 65.0;
float offset = 0.0;  // temp sensor offset adjustment

const unsigned long MIN_INTERVAL = 20000UL; // 20s min ON/OFF
unsigned long lastSwitch = 0;
bool relayState = false;
bool decimalUsed = false;
bool hyphenUsed = false;

// State machine for UI
enum State
{
  MAIN,
  INPUT_TEMP,
  ASSIGN_TEMP,
  INPUT_HUM,
  ASSIGN_HUM
};
State state = MAIN;

String inputStr = "";
float candidateVal = 0.0;
unsigned long lastMainRefresh = 0;

// Egg-turn schedule hours (24h)
const int turnHours[] = {8, 12, 16, 20};
bool turnTriggered[4] = {false, false, false, false}; // prevent re-trigger same minute

// ================= helpers =================
void beepShort()
{
  tone(BUZZER_PIN, 2000);
  delay(80);
  noTone(BUZZER_PIN);
}
void beepLong()
{
  tone(BUZZER_PIN, 1200);
  delay(600);
  noTone(BUZZER_PIN);
}

void centerPrintLine(const char *s, int row)
{
  int len = strlen(s);
  int pad = (16 - len) / 2;
  lcd.setCursor(0, row);
  for (int i = 0; i < pad; i++)
    lcd.print(' ');
  lcd.print(s);
  for (int i = pad + len; i < 16; i++)
    lcd.print(' ');
}

void showStartup()
{
  lcd.clear();
  centerPrintLine("Incubator is", 0);
  centerPrintLine("   ready...", 1);
  delay(1000);
}

void showMain(float t, float h)
{
  // lcd.clear();
  char buf[17];
  // format fits 16 chars: "T:37.0  H:50%"
  snprintf(buf, 17, "T:%4.1f  H:%3.0f%%", t, h);
  // snprintf(
  //   buf,
  //   17,
  //   "T:%4.1f R:%s",
  //   t,
  //   relayState ? "ON" : "OFF"
  // );

  
  lcd.setCursor(0, 0);
  lcd.print("                "); // clear row
  lcd.setCursor(0, 0);
  lcd.print(buf);

  lcd.setCursor(0, 1);
  lcd.print("A:SetT  B:SetHum");

  // lcd.setCursor(0, 0);
  // lcd.print(buf);
  // lcd.setCursor(0, 1);
  // lcd.print("A:SetT  B:SetHum");
}

void showCurrentThenInput(const char *label, float current)
{
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(label);
  lcd.setCursor(0, 1);
  lcd.print("Current:");
  if (strcmp(label, "Set: Temp") == 0)
    lcd.print(current, 1);
  else
    lcd.print((int)current);
  delay(1100);
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("New ");
  lcd.print(label + 4); // prints "Temp" or "Hum"
  lcd.setCursor(0, 1);
  lcd.print("> ");
}

void showAssignPage(const char *label)
{
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(label);
  lcd.setCursor(0, 1);
  lcd.print("A:setON  B:setOFF");
}

void saveSettings()
{
  prefs.putFloat("tOn", tempOn);
  prefs.putFloat("tOff", tempOff);
  prefs.putFloat("hOn", humOn);
  prefs.putFloat("hOff", humOff);
  prefs.putFloat("offset", offset);
  beepShort();
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Settings Saved");
  delay(1000);
}

// get current hour/minute via NTP-synced time
void getLocalTimeHM(int &hour, int &minute)
{
  time_t now;
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo))
  {
    hour = -1;
    minute = -1;
    return;
  }
  hour = timeinfo.tm_hour;
  minute = timeinfo.tm_min;
}

// initialize Wi-Fi + NTP (non-blocking attempt)
// void initWiFiAndTime(){
//   WiFi.mode(WIFI_STA);
//   WiFi.begin(WIFI_SSID, WIFI_PASS);
//   unsigned long start = millis();
//   // try to connect for up to 6 seconds (quick attempt)
//   while (WiFi.status() != WL_CONNECTED && millis() - start < 6000) {
//     delay(200);
//   }
//   // configure NTP time (works even if WiFi failed; getLocalTime will fail until time available)
//   configTime(gmtOffset_sec, daylightOffset_sec, "pool.ntp.org", "time.nist.gov");
// }

// check egg-turn schedule and trigger message + beep when hit
void checkEggTurnSchedule()
{
  int hour, minute;
  getLocalTimeHM(hour, minute);
  if (hour < 0)
    return; // no time yet
  for (int i = 0; i < 4; i++)
  {
    if (hour == turnHours[i] && minute == 0)
    {
      if (!turnTriggered[i])
      {
        // trigger reminder
        for (int j = 0; j < 2; j++)
        {
          beepShort();
          delay(150);
        }
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("TURN EGGS NOW");
        lcd.setCursor(0, 1);
        lcd.print("Press any key");
        // wait for acknowledge
        while (!keypad.getKey())
        {
          delay(50);
        }
        // acknowledged
        turnTriggered[i] = true;
        // small pause then return to main
        delay(300);
      }
    }
    else
    {
      // reset trigger flag when minute != 0 or hour moved
      if (hour != turnHours[i])
        turnTriggered[i] = false;
      // if same hour but minute !=0, leave it false to allow triggering at minute==0
    }
  }
}

float readThermistorC() {
  int raw = analogRead(THERMISTOR_PIN);

  float resistance = SERIES_RESISTOR * raw / (4095.0 - raw);


  float temperature;
  temperature = resistance / NOMINAL_RESISTANCE;
  temperature = log(temperature);
  temperature /= BETA_COEFFICIENT;
  temperature += 1.0 / (NOMINAL_TEMPERATURE + 273.15);
  temperature = 1.0 / temperature;
  temperature -= 273.15;

  return temperature + offset; 
}

// ================= setup & loop =================
void setup()
{
  Serial.begin(115200);
  Wire.begin(21, 22);
  dht.begin();
  analogSetAttenuation(ADC_11db);

  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, RELAY_OFF);
  pinMode(BUZZER_PIN, OUTPUT);
  lcd.init();
  lcd.backlight();



  // load saved prefs
  prefs.begin("incub", false);
  tempOn = prefs.getFloat("tOn", tempOn);
  tempOff = prefs.getFloat("tOff", tempOff);
  humOn = prefs.getFloat("hOn", humOn);
  humOff = prefs.getFloat("hOff", humOff);
  offset = prefs.getFloat("offset", offset);

  showStartup();
  // initWiFiAndTime();
}

void loop()
{
  // read sensors
  float t = readThermistorC();
  // float t = NAN;
  float h = dht.readHumidity();

  // sensor fail-safe
  if (isnan(t))
  {
    digitalWrite(RELAY_PIN, RELAY_OFF);
    relayState = false;
    beepLong();
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Sensor ERROR!");
    lcd.setCursor(0, 1);
    lcd.print("Heater OFF");
    delay(1200);
    return;
  }

  char k = keypad.getKey();

  // check egg-turn schedule in background (only if NTP synced)
  // checkEggTurnSchedule();

  switch (state)
  {
  case MAIN:
    
    if (millis() - lastMainRefresh > 800)
    {
      showMain(t, h);
      lastMainRefresh = millis();
    }


    // menu keys

    if (k == 'A')
    {
      // lcd.clear();
      // lcd.setCursor(0, 0);
      // lcd.print("Pressed A");
      beepShort();
      inputStr = "";
      state = INPUT_TEMP;
      showCurrentThenInput("Set: Temp", tempOn);
      break;
    }
    if (k == 'B')
    {
      beepShort();
      inputStr = "";
      state = INPUT_HUM;
      showCurrentThenInput("Set: Hum", humOn);
      break;
    }
    // temperature control using tempOn/tempOff with min interval
    {
      unsigned long now = millis();
      if (!relayState && t <= tempOn && (now - lastSwitch) > MIN_INTERVAL)
      {
        relayState = true;
        digitalWrite(RELAY_PIN, RELAY_ON);
        lastSwitch = now;
      }

      if (relayState && t >= tempOff && (now - lastSwitch) > MIN_INTERVAL)
      {
        relayState = false;
        digitalWrite(RELAY_PIN, RELAY_OFF);
        lastSwitch = now;
      }

    }
    break;

  case INPUT_TEMP:
    if (k){
      if (k == '#')
      {
        candidateVal = inputStr.toFloat();
        beepShort();
        showAssignPage("Assign Temp:");
        state = ASSIGN_TEMP;
        decimalUsed = false;
        hyphenUsed = false;
      }
      else if (k == 'D')
      {
        if (inputStr.length())
          inputStr.remove(inputStr.length() - 1);
        beepShort();
        lcd.setCursor(2, 1);
        lcd.print(inputStr);
        lcd.print("    ");
      }
      else if (k == '.')
      {
        if (!decimalUsed) {
          inputStr += k;
          decimalUsed = true;
        }
        beepShort();
        lcd.setCursor(2, 1);
        lcd.print(inputStr);
      }
      else if (k == 'C')
      {
        if (!hyphenUsed && inputStr.length() == 0) {
          inputStr += k;
          hyphenUsed = true;
        }
        beepShort();
        lcd.setCursor(2, 1);
        lcd.print(inputStr);
      }
      else
      {
        if (inputStr.length() < 5)
        {
          inputStr += k;
          beepShort();
          lcd.setCursor(2, 1);
          lcd.print(inputStr);
        }
      }
    }
    break;

  case ASSIGN_TEMP:
    if (k == 'A' || k == 'B' || k == '-')
    {
      if (k == 'A')
      { // set ON
        tempOn = candidateVal;
        if (tempOff <= tempOn)
          tempOff = tempOn + 0.8;
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Temp ON set:");
        lcd.setCursor(0, 1);
        lcd.print(tempOn, 1);
        delay(1000);
      }
      else if (k == 'B')
      { // set OFF
        tempOff = candidateVal;
        if (tempOff <= tempOn)
        {
          tempOff = tempOn + 0.8;
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("Invalid OFF");
          lcd.setCursor(0, 1);
          lcd.print("Adj:+0.8");
          delay(1100);
        }
        else
        {
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("Temp OFF set:");
          lcd.setCursor(0, 1);
          lcd.print(tempOff, 1);
          delay(1000);
        }
      }
      //temperature calibration
      else {
        offset += candidateVal;
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Offset:");
        lcd.print(offset, 1);
        delay(1000);

      }
      saveSettings();
      state = MAIN;
      inputStr = "";
    }
    break;

  case INPUT_HUM:
    if (k)
    {
      if (k == '#')
      {
        candidateVal = inputStr.toFloat();
        beepShort();
        showAssignPage("Assign Hum:");
        state = ASSIGN_HUM;
        decimalUsed = false;
      }
      else if (k == 'D')
      {
        if (inputStr.length())
          inputStr.remove(inputStr.length() - 1);
        beepShort();
        lcd.setCursor(2, 1);
        lcd.print(inputStr);
        lcd.print("   ");
      }
      else if (k == '.')
      {
        if (!decimalUsed) {
          inputStr += k;
          decimalUsed = true;
        }
        beepShort();
        lcd.setCursor(2, 1);
        lcd.print(inputStr);
      }
      else
      {
        if (inputStr.length() < 3)
        {
          inputStr += k;
          beepShort();
          lcd.setCursor(2, 1);
          lcd.print(inputStr);
        }
      }
    }
    break;

  case ASSIGN_HUM:
    if (k == 'A' || k == 'B')
    {
      if (k == 'A')
      {
        humOn = candidateVal;
        if (humOff <= humOn)
          humOff = humOn + 10;
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Hum ON set:");
        lcd.setCursor(0, 1);
        lcd.print((int)humOn);
        delay(1000);
      }
      else
      {
        humOff = candidateVal;
        if (humOff <= humOn)
        {
          humOff = humOn + 10;
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("Invalid OFF");
          lcd.setCursor(0, 1);
          lcd.print("Adj:+10");
          delay(1100);
        }
        else
        {
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("Hum OFF set:");
          lcd.setCursor(0, 1);
          lcd.print((int)humOff);
          delay(1000);
        }
      }
      saveSettings();
      state = MAIN;
      inputStr = "";
    }
    break;
  }

  delay(60);
}
