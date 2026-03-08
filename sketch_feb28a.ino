/*
 * ==========================================
 *  ESP32 RFID Door Lock - Complete
 *  Blynk + Firebase Edition
 *  Dynamic Card Management (เพิ่ม/ลบบัตรได้)
 * ==========================================
 */

#define BLYNK_TEMPLATE_ID "TMPL69JeEbHZk"
#define BLYNK_TEMPLATE_NAME "RFID Door Lock"
#define BLYNK_AUTH_TOKEN "EF6M3ySLfDlinae4PXv4PfEhzp5erwSJ"

#define BLYNK_PRINT Serial

#include <SPI.h>
#include <MFRC522.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <time.h>
#include <BlynkSimpleEsp32.h>
#include <Firebase_ESP_Client.h>
#include <addons/TokenHelper.h>

// ========== Pin Definitions ==========
#define SS_PIN      5
#define RST_PIN     27
#define SERVO_PIN   13
#define BUZZER_PIN  25
#define BUTTON_PIN  26

// ========== WiFi ==========
const char* ssid     = "Plang_2.4GHz";
const char* password = "0902377787";

// ========== Blynk Auth ==========
char blynk_auth[] = BLYNK_AUTH_TOKEN;

// ========== Blynk Virtual Pins ==========
#define VPIN_DOOR_STATUS     V0
#define VPIN_UNLOCK_BTN      V1
#define VPIN_LAST_ACCESS     V2
#define VPIN_CARD_UID        V3
#define VPIN_WIFI_RSSI       V4
#define VPIN_MEMORY          V5
#define VPIN_UPTIME          V6
#define VPIN_DOOR_LED        V7
#define VPIN_TOTAL_LOGS      V8
#define VPIN_ADD_CARD_MODE   V9   // 🆕 โหมดเพิ่มบัตร
#define VPIN_DELETE_CARD_MODE V10 // 🆕 โหมดลบบัตร
#define VPIN_CARD_COUNT      V11  // 🆕 จำนวนบัตร

// ========== Firebase ==========
#define API_KEY      "AIzaSyD-XzXW0wAFHoHGBEBLe7icBhuX3PCrbbA"
#define DATABASE_URL "https://door-lock-239c1-default-rtdb.asia-southeast1.firebasedatabase.app/"

// ========== NTP Server ==========
const char* ntpServer = "pool.ntp.org";
const long  gmtOffset = 25200;
const int   dstOffset = 0;

// ========== Objects ==========
MFRC522 rfid(SS_PIN, RST_PIN);
LiquidCrystal_I2C lcd(0x27, 16, 2);
Servo myServo;
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
BlynkTimer timer;

// ========== Dynamic Card Storage (เก็บในหน่วยความจำ) ==========
struct CardInfo {
  String uid;
  String name;
};

const int MAX_CARDS = 50;  // จำนวนบัตรสูงสุด
CardInfo authorizedCards[MAX_CARDS];
int cardCount = 0;  // จำนวนบัตรปัจจุบัน

// ========== Settings ==========
const int LOCK_ANGLE   = 85;
const int UNLOCK_ANGLE = 180;
const int UNLOCK_DURATION  = 6000;

// ========== Card Management Mode ==========
bool addCardMode = false;     // โหมดเพิ่มบัตร
bool deleteCardMode = false;  // โหมดลบบัตร
String pendingCardUID = "";   // UID ที่รอบันทึก

// ========== Connection Management ==========
unsigned long lastWiFiCheck      = 0;
unsigned long lastFirebaseCheck  = 0;
unsigned long lastMemoryCheck    = 0;
unsigned long lastBlynkUpdate    = 0;

const unsigned long WIFI_CHECK_INTERVAL     = 30000;
const unsigned long FIREBASE_CHECK_INTERVAL = 60000;
const unsigned long MEMORY_CHECK_INTERVAL   = 10000;
const unsigned long BLYNK_UPDATE_INTERVAL   = 2000;

int wifiReconnectCount = 0;
int firebaseReconnectCount = 0;

// ========== State ==========
bool isDoorOpen = false;
unsigned long lastButtonPress = 0;
const int BUTTON_DEBOUNCE = 500;

int grantedLogIndex = 0;
int deniedLogIndex = 0;
int totalLogIndex = 0;

String lastAccessName = "None";
String lastAccessUID = "-";
String lastAccessTime = "-";

// ====================================
//      📱 BLYNK FUNCTIONS
// ====================================

BLYNK_WRITE(VPIN_UNLOCK_BTN) {
  int value = param.asInt();
  
  if (value == 1) {
    Serial.println("\n📱 Blynk Remote Unlock!");
    blynkRemoteOpen();
  }
}

// 🆕 โหมดเพิ่มบัตร
BLYNK_WRITE(VPIN_ADD_CARD_MODE) {
  int value = param.asInt();
  
  if (value == 1) {
    addCardMode = true;
    deleteCardMode = false;
    
    Serial.println("\n➕ Add Card Mode: ON");
    Serial.println("   Scan a new card to add...");
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("  ADD CARD MODE ");
    lcd.setCursor(0, 1);
    lcd.print("  Scan Card... ");
    
    beepShort();
    
    Blynk.virtualWrite(VPIN_DELETE_CARD_MODE, 0);
  } else {
    addCardMode = false;
    
    Serial.println("➕ Add Card Mode: OFF");
    
    showWelcomeScreen();
  }
}

// 🆕 โหมดลบบัตร
BLYNK_WRITE(VPIN_DELETE_CARD_MODE) {
  int value = param.asInt();
  
  if (value == 1) {
    deleteCardMode = true;
    addCardMode = false;
    
    Serial.println("\n🗑️ Delete Card Mode: ON");
    Serial.println("   Scan a card to delete...");
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" DELETE CARD    ");
    lcd.setCursor(0, 1);
    lcd.print("  Scan Card... ");
    
    beepShort();
    
    Blynk.virtualWrite(VPIN_ADD_CARD_MODE, 0);
  } else {
    deleteCardMode = false;
    
    Serial.println("🗑️ Delete Card Mode: OFF");
    
    showWelcomeScreen();
  }
}

void updateBlynkDashboard() {
  if (Blynk.connected()) {
    Blynk.virtualWrite(VPIN_DOOR_STATUS, isDoorOpen ? "🔓 Unlocked" : "🔒 Locked");
    
    if (isDoorOpen) {
      Blynk.setProperty(VPIN_DOOR_LED, "color", "#00FF00");
    } else {
      Blynk.setProperty(VPIN_DOOR_LED, "color", "#FF0000");
    }
    
    String lastAccess = "👤 " + lastAccessName + "\n🔖 " + lastAccessUID + "\n📅 " + lastAccessTime;
    Blynk.virtualWrite(VPIN_LAST_ACCESS, lastAccess);
    
    Blynk.virtualWrite(VPIN_WIFI_RSSI, WiFi.RSSI());
    Blynk.virtualWrite(VPIN_MEMORY, ESP.getFreeHeap() / 1024);
    Blynk.virtualWrite(VPIN_UPTIME, millis() / 1000);
    Blynk.virtualWrite(VPIN_TOTAL_LOGS, totalLogIndex);
    Blynk.virtualWrite(VPIN_CARD_COUNT, cardCount);  // 🆕 จำนวนบัตร
  }
}

void sendBlynkNotification(String title, String message) {
  if (Blynk.connected()) {
    Blynk.logEvent("door_event", title + ": " + message);
    Serial.println("   📱 Blynk Notification Sent!");
  }
}

// ====================================
//      🔊 BUZZER FUNCTIONS
// ====================================

void beepShort() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(100);
  digitalWrite(BUZZER_PIN, LOW);
}

void beepLong() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(500);
  digitalWrite(BUZZER_PIN, LOW);
}

void beepGranted() {
  beepShort();
  delay(100);
  beepShort();
}

void beepDenied() {
  for (int i = 0; i < 3; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(150);
    digitalWrite(BUZZER_PIN, LOW);
    delay(150);
  }
}

void beepRemote() {
  beepLong();
}

void beepButton() {
  beepShort();
}

void beepError() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(100);
  digitalWrite(BUZZER_PIN, LOW);
  delay(100);
  digitalWrite(BUZZER_PIN, HIGH);
  delay(100);
  digitalWrite(BUZZER_PIN, LOW);
}

void beepSuccess() {
  for (int i = 0; i < 3; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(50);
    digitalWrite(BUZZER_PIN, LOW);
    delay(50);
  }
}

// ====================================
//      🔑 DYNAMIC CARD MANAGEMENT
// ====================================

// โหลดบัตรทั้งหมดจาก Firebase
void loadCardsFromFirebase() {
  if (!Firebase.ready()) {
    Serial.println("⚠️ Firebase not ready, using default card");
    
    // ใช้บัตรเริ่มต้น
    authorizedCards[0].uid = "CA:9D:6A:06";
    authorizedCards[0].name = "Plang";
    cardCount = 1;
    return;
  }

  Serial.println("\n📥 Loading cards from Firebase...");
  
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Loading Cards..");

  if (Firebase.RTDB.getJSON(&fbdo, "/cards")) {
    FirebaseJson json = fbdo.jsonObject();
    FirebaseJsonData result;
    
    cardCount = 0;
    
    // วนอ่านบัตรทั้งหมด
    for (int i = 0; i < MAX_CARDS; i++) {
      String uidPath = String(i) + "/uid";
      String namePath = String(i) + "/name";
      
      if (json.get(result, uidPath)) {
        String uid = result.stringValue;
        
        if (json.get(result, namePath)) {
          String name = result.stringValue;
          
          authorizedCards[cardCount].uid = uid;
          authorizedCards[cardCount].name = name;
          cardCount++;
          
          Serial.println("   ✅ [" + String(cardCount-1) + "] " + name + " (" + uid + ")");
        }
      } else {
        break;  // ไม่มีบัตรแล้ว
      }
    }
    
    Serial.println("   📊 Total cards: " + String(cardCount));
    
    lcd.setCursor(0, 1);
    lcd.print("Cards: " + String(cardCount) + "       ");
    
  } else {
    Serial.println("   ⚠️ No cards in database, using default");
    
    // ใช้บัตรเริ่มต้น
    authorizedCards[0].uid = "CA:9D:6A:06";
    authorizedCards[0].name = "Plang";
    cardCount = 1;
    
    // บันทึกบัตรเริ่มต้นลง Firebase
    saveCardToFirebase(authorizedCards[0].uid, authorizedCards[0].name, 0);
  }
  
  delay(1500);
}

// เพิ่มบัตรใหม่
void addNewCard(String uid, String name) {
  if (cardCount >= MAX_CARDS) {
    Serial.println("❌ Card limit reached! (" + String(MAX_CARDS) + ")");
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" CARD LIMIT!   ");
    lcd.setCursor(0, 1);
    lcd.print(" Max: " + String(MAX_CARDS) + " cards ");
    
    beepError();
    delay(2000);
    return;
  }

  // เพิ่มในหน่วยความจำ
  authorizedCards[cardCount].uid = uid;
  authorizedCards[cardCount].name = name;
  
  // บันทึกลง Firebase
  if (saveCardToFirebase(uid, name, cardCount)) {
    Serial.println("\n✅ Card Added!");
    Serial.println("   [" + String(cardCount) + "] " + name + " (" + uid + ")");
    
    cardCount++;
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" CARD ADDED!   ");
    lcd.setCursor(0, 1);
    lcd.print(" " + name + "        ");
    
    beepSuccess();
    
    sendBlynkNotification("Card Added", name + " - " + uid);
    updateBlynkDashboard();
    
  } else {
    Serial.println("❌ Failed to save card");
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" SAVE FAILED!  ");
    
    beepError();
  }
  
  delay(2000);
  
  // ปิดโหมดเพิ่มบัตร
  addCardMode = false;
  Blynk.virtualWrite(VPIN_ADD_CARD_MODE, 0);
  
  showWelcomeScreen();
}

// ลบบัตร
void deleteCard(String uid) {
  int index = findCardIndex(uid);
  
  if (index == -1) {
    Serial.println("❌ Card not found: " + uid);
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" CARD NOT FOUND");
    lcd.setCursor(0, 1);
    lcd.print(" " + uid.substring(0, 14));
    
    beepError();
    delay(2000);
    
    deleteCardMode = false;
    Blynk.virtualWrite(VPIN_DELETE_CARD_MODE, 0);
    showWelcomeScreen();
    return;
  }

  String deletedName = authorizedCards[index].name;
  
  Serial.println("\n🗑️ Deleting card...");
  Serial.println("   [" + String(index) + "] " + deletedName + " (" + uid + ")");

  // ลบจาก Firebase
  if (deleteCardFromFirebase(index)) {
    
    // ลบจากหน่วยความจำ (shift array)
    for (int i = index; i < cardCount - 1; i++) {
      authorizedCards[i] = authorizedCards[i + 1];
    }
    cardCount--;
    
    // อัปเดต Firebase ทั้งหมดใหม่
    rebuildCardsInFirebase();
    
    Serial.println("   ✅ Card Deleted!");
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" CARD DELETED! ");
    lcd.setCursor(0, 1);
    lcd.print(" " + deletedName + "        ");
    
    beepSuccess();
    
    sendBlynkNotification("Card Deleted", deletedName + " - " + uid);
    updateBlynkDashboard();
    
  } else {
    Serial.println("   ❌ Delete failed!");
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" DELETE FAILED!");
    
    beepError();
  }
  
  delay(2000);
  
  // ปิดโหมดลบบัตร
  deleteCardMode = false;
  Blynk.virtualWrite(VPIN_DELETE_CARD_MODE, 0);
  
  showWelcomeScreen();
}

// บันทึกบัตรลง Firebase
bool saveCardToFirebase(String uid, String name, int index) {
  if (!Firebase.ready()) return false;

  String path = "/cards/" + String(index);
  
  bool success = true;
  success &= Firebase.RTDB.setString(&fbdo, path + "/uid", uid);
  success &= Firebase.RTDB.setString(&fbdo, path + "/name", name);
  
  return success;
}

// ลบบัตรจาก Firebase
bool deleteCardFromFirebase(int index) {
  if (!Firebase.ready()) return false;

  String path = "/cards/" + String(index);
  return Firebase.RTDB.deleteNode(&fbdo, path);
}

// สร้างโครงสร้างบัตรใหม่ใน Firebase (หลังลบ)
void rebuildCardsInFirebase() {
  if (!Firebase.ready()) return;

  Serial.println("   🔄 Rebuilding cards in Firebase...");
  
  // ลบทั้งหมดก่อน
  Firebase.RTDB.deleteNode(&fbdo, "/cards");
  
  // บันทึกใหม่ทั้งหมด
  for (int i = 0; i < cardCount; i++) {
    saveCardToFirebase(authorizedCards[i].uid, authorizedCards[i].name, i);
  }
  
  Serial.println("   ✅ Rebuild complete!");
}

// หาตำแหน่งบัตรจาก UID
int findCardIndex(String uid) {
  for (int i = 0; i < cardCount; i++) {
    if (authorizedCards[i].uid == uid) {
      return i;
    }
  }
  return -1;
}

// ตรวจสอบว่าบัตรอยู่ในระบบไหม
String getCardName(String uid) {
  for (int i = 0; i < cardCount; i++) {
    if (authorizedCards[i].uid == uid) {
      return authorizedCards[i].name;
    }
  }
  return "";
}

// ====================================
//      📊 MEMORY & HEALTH CHECK
// ====================================

void checkMemory() {
  unsigned long now = millis();
  
  if (now - lastMemoryCheck >= MEMORY_CHECK_INTERVAL) {
    lastMemoryCheck = now;
    
    size_t freeHeap = ESP.getFreeHeap();
    
    Serial.println("\n📊 Memory: " + String(freeHeap / 1024) + " KB");
    
    if (freeHeap < 50000) {
      Serial.println("   ⚠️ LOW MEMORY!");
      beepError();
      
      Firebase.reset(&config);
      delay(1000);
      Firebase.begin(&config, &auth);
      
      Serial.println("   🔄 Firebase Reset");
    }
  }
}

// ====================================
//      📡 WiFi CONNECTION MANAGER
// ====================================

void checkWiFiConnection() {
  unsigned long now = millis();
  
  if (now - lastWiFiCheck >= WIFI_CHECK_INTERVAL) {
    lastWiFiCheck = now;
    
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("\n⚠️ WiFi Lost! Reconnecting...");
      wifiReconnectCount++;
      
      lcd.clear();
      lcd.setCursor(0, 0);
      lcd.print("WiFi Lost!     ");
      lcd.setCursor(0, 1);
      lcd.print("Reconnecting...");
      
      beepError();
      
      WiFi.disconnect();
      delay(1000);
      connectWiFi();
      
      if (WiFi.status() == WL_CONNECTED) {
        Firebase.reconnectWiFi(true);
        Blynk.connect();
        syncNTP();
      }
      
      showWelcomeScreen();
    } else {
      Serial.println("✅ WiFi OK (" + String(WiFi.RSSI()) + " dBm)");
    }
  }
}

// ====================================
//      🔥 FIREBASE CONNECTION MANAGER
// ====================================

void checkFirebaseConnection() {
  unsigned long now = millis();
  
  if (now - lastFirebaseCheck >= FIREBASE_CHECK_INTERVAL) {
    lastFirebaseCheck = now;
    
    if (!Firebase.ready()) {
      Serial.println("\n⚠️ Firebase Lost! Reconnecting...");
      firebaseReconnectCount++;
      
      lcd.clear();
      lcd.setCursor(0, 0);
      lcd.print("Firebase Lost! ");
      lcd.setCursor(0, 1);
      lcd.print("Reconnecting...");
      
      beepError();
      
      Firebase.reset(&config);
      delay(1000);
      
      Firebase.signUp(&config, &auth, "", "");
      Firebase.begin(&config, &auth);
      Firebase.reconnectWiFi(true);
      
      delay(2000);
      
      if (Firebase.ready()) {
        Serial.println("   ✅ Firebase OK!");
      } else {
        Serial.println("   ❌ Firebase Failed!");
      }
      
      showWelcomeScreen();
    } else {
      Serial.println("✅ Firebase OK");
    }
  }
}

// ====================================
//      🔘 BUTTON FUNCTION
// ====================================

void checkExitButton() {
  int buttonState = digitalRead(BUTTON_PIN);
  
  if (buttonState == LOW) {
    unsigned long now = millis();
    
    if (now - lastButtonPress > BUTTON_DEBOUNCE) {
      lastButtonPress = now;
      
      Serial.println("\n🔘 Button Press!");
      beepButton();
      buttonOpen();
    }
  }
}

void buttonOpen() {
  Serial.println(">> Button Open (No Log)");

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(" BUTTON  PRESS  ");
  lcd.setCursor(0, 1);
  lcd.print("Door Unlocking..");

  myServo.write(UNLOCK_ANGLE);
  isDoorOpen = true;
  
  updateBlynkDashboard();

  sendBlynkNotification("Exit Button", "Door opened from exit button");

  delay(UNLOCK_DURATION);

  myServo.write(LOCK_ANGLE);
  isDoorOpen = false;
  
  if (Firebase.ready()) {
    Firebase.RTDB.setString(&fbdo, "/door/status", "locked");
  }
  
  updateBlynkDashboard();

  Serial.println(">> Door Locked (No Log Saved)");
  showWelcomeScreen();
}

// ====================================
//      🚀 SETUP
// ====================================

void setup() {
  delay(1000);
  Serial.begin(115200);

  Serial.println("\n╔════════════════════════════════════════╗");
  Serial.println("║  ESP32 RFID Door Lock System          ║");
  Serial.println("║  Dynamic Card Management              ║");
  Serial.println("╚════════════════════════════════════════╝\n");

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  beepShort();
  delay(200);
  beepShort();

  SPI.begin();
  rfid.PCD_Init();
  delay(100);

  byte version = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  Serial.print("RC522: 0x");
  Serial.println(version, HEX);
  
  if (version == 0x82) {
    Serial.println("   ⚠️ RC522 Clone");
  } else if (version == 0x91 || version == 0x92) {
    Serial.println("   ✅ Original MFRC522");
  } else if (version == 0x00 || version == 0xFF) {
    Serial.println("   ❌ RC522 Error!");
  }

  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("  System Init  ");
  delay(1500);

  myServo.attach(SERVO_PIN);
  myServo.write(LOCK_ANGLE);
  Serial.println("🔒 Servo: Locked at " + String(LOCK_ANGLE) + "°");

  connectWiFi();
  
  Serial.println("\n📱 Connecting to Blynk...");
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Blynk Init...  ");
  
  Blynk.config(blynk_auth);
  Blynk.connect();
  
  int timeout = 0;
  while (!Blynk.connected() && timeout < 10) {
    delay(500);
    Serial.print(".");
    timeout++;
  }
  
  if (Blynk.connected()) {
    Serial.println("\n   ✅ Blynk Connected!");
    lcd.setCursor(0, 1);
    lcd.print("Blynk OK!      ");
  } else {
    Serial.println("\n   ⚠️ Blynk Failed!");
    lcd.setCursor(0, 1);
    lcd.print("Blynk Offline! ");
  }
  delay(1500);
  
  syncNTP();
  initFirebase();
  
  // 🆕 โหลดบัตรจาก Firebase
  loadCardsFromFirebase();
  
  timer.setInterval(BLYNK_UPDATE_INTERVAL, updateBlynkDashboard);

  showWelcomeScreen();
  beepGranted();
  
  Serial.println("\n✅ System Ready!");
  Serial.println("\n💡 Features:");
  Serial.println("   - Dynamic Card Management ✅");
  Serial.println("   - Add Card via Blynk ✅");
  Serial.println("   - Delete Card via Blynk ✅");
  Serial.println("   - Total Cards: " + String(cardCount) + "\n");
  
  lastWiFiCheck = millis();
  lastFirebaseCheck = millis();
  lastMemoryCheck = millis();
  
  updateBlynkDashboard();
}

// ====================================
//      🔄 MAIN LOOP
// ====================================

void loop() {
  Blynk.run();
  timer.run();
  
  checkMemory();
  checkWiFiConnection();
  checkFirebaseConnection();
  checkFirebaseCommand();
  checkExitButton();

  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) {
    return;
  }

  String uidStr = getUIDString(rfid.uid.uidByte, rfid.uid.size);

  Serial.println("\n🔖 Card: " + uidStr);

  // 🆕 ตรวจสอบโหมด
  if (addCardMode) {
    // โหมดเพิ่มบัตร
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(" ENTER NAME:   ");
    lcd.setCursor(0, 1);
    lcd.print(" Use Blynk App ");
    
    pendingCardUID = uidStr;
    
    // ให้ผู้ใช้ใส่ชื่อผ่าน Blynk App
    Blynk.virtualWrite(VPIN_CARD_UID, uidStr);
    sendBlynkNotification("New Card Scanned", "UID: " + uidStr + " - Please enter name via app");
    
    // ใส่ชื่อชั่วคราว (หรือให้ผู้ใช้แก้ทาง Firebase)
    String tempName = "Card_" + uidStr.substring(0, 5);
    addNewCard(uidStr, tempName);
    
  } else if (deleteCardMode) {
    // โหมดลบบัตร
    deleteCard(uidStr);
    
  } else {
    // โหมดปกติ - ตรวจสอบการเข้า
    String cardName = getCardName(uidStr);

    if (cardName != "") {
      accessGranted(uidStr, cardName);
    } else {
      accessDenied(uidStr);
    }
  }

  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
}

// ====================================
//      🔥 FIREBASE FUNCTIONS
// ====================================

void initFirebase() {
  Serial.println("\n🔥 Firebase Init...");
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Firebase Init...");

  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  config.token_status_callback = tokenStatusCallback;
  
  config.timeout.serverResponse = 10 * 1000;
  config.timeout.socketConnection = 10 * 1000;
  
  Firebase.reconnectWiFi(true);
  Firebase.signUp(&config, &auth, "", "");
  Firebase.begin(&config, &auth);

  delay(2000);

  if (Firebase.ready()) {
    Firebase.RTDB.setString(&fbdo, "/door/status", "locked");
    Firebase.RTDB.setString(&fbdo, "/door/command", "none");

    if (Firebase.RTDB.getInt(&fbdo, "/logIndex/granted")) {
      grantedLogIndex = fbdo.intData();
      Serial.println("   Granted Index: " + String(grantedLogIndex));
    } else {
      grantedLogIndex = 0;
      Firebase.RTDB.setInt(&fbdo, "/logIndex/granted", 0);
    }

    if (Firebase.RTDB.getInt(&fbdo, "/logIndex/denied")) {
      deniedLogIndex = fbdo.intData();
      Serial.println("   Denied Index: " + String(deniedLogIndex));
    } else {
      deniedLogIndex = 0;
      Firebase.RTDB.setInt(&fbdo, "/logIndex/denied", 0);
    }

    if (Firebase.RTDB.getInt(&fbdo, "/logIndex/total")) {
      totalLogIndex = fbdo.intData();
      Serial.println("   Total Index: " + String(totalLogIndex));
    } else {
      totalLogIndex = 0;
      Firebase.RTDB.setInt(&fbdo, "/logIndex/total", 0);
    }

    Serial.println("   ✅ Firebase OK!");
    lcd.setCursor(0, 1);
    lcd.print("Firebase OK!   ");
  } else {
    Serial.println("   ⚠️ Firebase Warning");
    lcd.setCursor(0, 1);
    lcd.print("Firebase Retry ");
  }

  delay(1500);
}

void checkFirebaseCommand() {
  if (!Firebase.ready()) return;

  if (Firebase.RTDB.getString(&fbdo, "/door/command")) {
    String cmd = fbdo.stringData();
    
    if (cmd == "open") {
      Serial.println("\n📱 Firebase Remote Open!");
      Firebase.RTDB.setString(&fbdo, "/door/command", "none");
      firebaseRemoteOpen();
    }
  }
}

void logToFirebase(String name, String uid, String status, String method) {
  if (!Firebase.ready()) {
    Serial.println("⚠️ Log skipped - Firebase not ready");
    return;
  }

  String path;

  if (status == "GRANTED" || status == "OPENED") {
    path = "/logs/granted/" + String(grantedLogIndex);
    Serial.print("   📝 Granted Log [" + String(grantedLogIndex) + "]");
  } else if (status == "DENIED") {
    path = "/logs/denied/" + String(deniedLogIndex);
    Serial.print("   📝 Denied Log [" + String(deniedLogIndex) + "]");
  } else {
    return;
  }

  bool success = true;
  success &= Firebase.RTDB.setString(&fbdo, path + "/datetime", getDateTimeString());
  success &= Firebase.RTDB.setString(&fbdo, path + "/name", name);
  success &= Firebase.RTDB.setString(&fbdo, path + "/uid", uid);
  success &= Firebase.RTDB.setString(&fbdo, path + "/status", status);
  success &= Firebase.RTDB.setString(&fbdo, path + "/method", method);

  if (success) {
    if (status == "GRANTED" || status == "OPENED") {
      grantedLogIndex++;
      Firebase.RTDB.setInt(&fbdo, "/logIndex/granted", grantedLogIndex);
    } else if (status == "DENIED") {
      deniedLogIndex++;
      Firebase.RTDB.setInt(&fbdo, "/logIndex/denied", deniedLogIndex);
    }

    totalLogIndex++;
    Firebase.RTDB.setInt(&fbdo, "/logIndex/total", totalLogIndex);

    String doorStatus = (status == "GRANTED" || status == "OPENED") ? "unlocked" : "locked";
    Firebase.RTDB.setString(&fbdo, "/door/status", doorStatus);

    Serial.println(" ✅");
  } else {
    Serial.println("   ⚠️ Log Failed");
  }
}

// ====================================
//      📡 NETWORK FUNCTIONS
// ====================================

void connectWiFi() {
  Serial.println("\n📡 WiFi...");
  
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Connecting WiFi");

  WiFi.disconnect();
  delay(100);
  
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  WiFi.begin(ssid, password);

  int timeout = 0;
  while (WiFi.status() != WL_CONNECTED && timeout < 20) {
    delay(500);
    Serial.print(".");
    timeout++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n   ✅ " + WiFi.localIP().toString());
    Serial.println("   RSSI: " + String(WiFi.RSSI()));

    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("WiFi Connected!");
    lcd.setCursor(0, 1);
    lcd.print(WiFi.localIP());
  } else {
    Serial.println("\n   ❌ Failed!");

    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("WiFi Failed!   ");
  }

  delay(2000);
}

void syncNTP() {
  Serial.println("\n⏰ NTP...");
  
  configTime(gmtOffset, dstOffset, ntpServer);

  struct tm timeinfo;
  int retry = 0;
  while (!getLocalTime(&timeinfo) && retry < 10) {
    delay(500);
    retry++;
  }

  if (retry < 10) {
    Serial.println("   ✅ " + getDateTimeString());
  }
}

// ====================================
//      🚪 ACCESS CONTROL
// ====================================

void accessGranted(String uid, String name) {
  Serial.println("\n✅ GRANTED: " + name);

  beepGranted();

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(" ACCESS GRANTED");
  lcd.setCursor(0, 1);
  lcd.print("Welcome " + name);

  delay(1000);

  myServo.write(UNLOCK_ANGLE);
  isDoorOpen = true;
  
  lastAccessName = name;
  lastAccessUID = uid;
  lastAccessTime = getDateTimeString();

  logToFirebase(name, uid, "GRANTED", "RFID");

  sendBlynkNotification("Access Granted", name + " unlocked the door");
  
  updateBlynkDashboard();

  delay(UNLOCK_DURATION);

  myServo.write(LOCK_ANGLE);
  isDoorOpen = false;
  
  if (Firebase.ready()) {
    Firebase.RTDB.setString(&fbdo, "/door/status", "locked");
  }
  
  updateBlynkDashboard();

  showWelcomeScreen();
}

void accessDenied(String uid) {
  Serial.println("\n❌ DENIED");

  beepDenied();

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(" ACCESS DENIED ");
  lcd.setCursor(0, 1);
  lcd.print(" UNKNOWN CARD  ");

  lastAccessName = "Unknown";
  lastAccessUID = uid;
  lastAccessTime = getDateTimeString();

  logToFirebase("Unknown", uid, "DENIED", "RFID");

  sendBlynkNotification("Access Denied", "Unknown card: " + uid);
  
  updateBlynkDashboard();

  delay(2000);
  showWelcomeScreen();
}

void blynkRemoteOpen() {
  Serial.println("\n📱 BLYNK REMOTE");

  beepRemote();

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(" BLYNK  REMOTE  ");
  lcd.setCursor(0, 1);
  lcd.print("Door Unlocking");

  myServo.write(UNLOCK_ANGLE);
  isDoorOpen = true;
  
  lastAccessName = "Blynk Remote";
  lastAccessUID = "-";
  lastAccessTime = getDateTimeString();

  logToFirebase("Blynk Remote", "-", "OPENED", "Blynk");
  
  updateBlynkDashboard();

  delay(UNLOCK_DURATION);

  myServo.write(LOCK_ANGLE);
  isDoorOpen = false;
  
  if (Firebase.ready()) {
    Firebase.RTDB.setString(&fbdo, "/door/status", "locked");
  }
  
  updateBlynkDashboard();

  showWelcomeScreen();
}

void firebaseRemoteOpen() {
  Serial.println("\n📱 FIREBASE REMOTE");

  beepRemote();

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("FIREBASE REMOTE");
  lcd.setCursor(0, 1);
  lcd.print("Door Unlocking");

  myServo.write(UNLOCK_ANGLE);
  isDoorOpen = true;
  
  lastAccessName = "Firebase Remote";
  lastAccessUID = "-";
  lastAccessTime = getDateTimeString();

  logToFirebase("Firebase Remote", "-", "OPENED", "Firebase");
  
  sendBlynkNotification("Remote Open", "Door opened via Firebase");
  updateBlynkDashboard();

  delay(UNLOCK_DURATION);

  myServo.write(LOCK_ANGLE);
  isDoorOpen = false;
  
  if (Firebase.ready()) {
    Firebase.RTDB.setString(&fbdo, "/door/status", "locked");
  }
  
  updateBlynkDashboard();

  showWelcomeScreen();
}

// ====================================
//      🛠️ HELPER FUNCTIONS
// ====================================

String getUIDString(byte *uid, byte size) {
  String result = "";
  for (byte i = 0; i < size; i++) {
    if (uid[i] < 0x10) result += "0";
    result += String(uid[i], HEX);
    if (i < size - 1) result += ":";
  }
  result.toUpperCase();
  return result;
}

String getDateTimeString() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) {
    return "No Time";
  }

  char buf[30];
  strftime(buf, sizeof(buf), "%d/%m/%Y %H:%M:%S", &timeinfo);
  return String(buf);
}

void showWelcomeScreen() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("  Door Locked  ");
  lcd.setCursor(0, 1);
  lcd.print(" Scan Your Card");  // ✅ ใหม่
}