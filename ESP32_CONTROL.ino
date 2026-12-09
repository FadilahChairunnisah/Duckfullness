#include <WiFi.h>
#include <FirebaseESP32.h>
#include <HX711.h>
#include <ESP32Servo.h>

// ==========================================
// 1. WIFI
// ==========================================
const char* WIFI_SSID     = "EL BIJI";
const char* WIFI_PASSWORD = "WKWKWKWK";

// ==========================================
// 2. FIREBASE (sama seperti contoh DHT11 yang berhasil)
// ==========================================
#define FIREBASE_HOST "peternakan-baee7-default-rtdb.asia-southeast1.firebasedatabase.app"
#define FIREBASE_AUTH "AIzaSyBGwMObydV3MHInVH1-Oq1_30rPiO-A9X0"

// Lokasi data di database (dashboard HTML membaca path ini juga)
const char* PATH_DATA    = "/peternakan/status";
const char* PATH_KONTROL = "/peternakan/kontrol";

FirebaseData firebaseData;
FirebaseData firebaseKontrol;
FirebaseAuth auth;
FirebaseConfig config;

const unsigned long intervalFirebase = 5000;   // kirim tiap 5 detik
unsigned long waktuFirebase = 0;
bool firebaseTerakhirOk = false;
String firebasePesan = "Belum pernah kirim";

// ==========================================
// PIN ESP32 DEVKIT V1
// ==========================================
const int pinWaterLevel = 34;
const int pinRelayPompa = 23;
const int pinDT         = 16;
const int pinSCK        = 17;
const int pinServo      = 18;

// ==========================================
// KALIBRASI SENSOR AIR (kalibrasi ulang!)
// ==========================================
const int nilaiKering = 200;
const int nilaiPenuh  = 3000;

const int batasAirRendah   = 20;
const int batasAirBerhenti = 60;

// ==========================================
// RELAY AKTIF LOW
// ==========================================
const int RELAY_ON  = LOW;
const int RELAY_OFF = HIGH;

bool pompaMenyala = false;

// ==========================================
// LOAD CELL DAN SERVO
// ==========================================
HX711 scale;
Servo servoKatup;

const float calibrationFactor = 22800.0;

const float batasBeratBuka  = 0.30;
const float batasBeratTutup = 1.50;

const int sudutTutup = 0;
const int sudutBuka  = 180;

bool katupTerbuka = false;
bool hx711Siap    = false;

// ==========================================
// MODE KONTROL (OTOMATIS / MANUAL)
// ==========================================
bool modeManual = false; // false = OTOMATIS, true = MANUAL

// ==========================================
// PENGATURAN WAKTU
// ==========================================
unsigned long waktuKirim = 0;
const unsigned long intervalKirim = 1000;

unsigned long waktuCekHX711 = 0;
const unsigned long intervalCekHX711 = 1000;

unsigned long waktuCekWiFi = 0;

// Data terakhir (untuk Firebase)
int   g_nilaiAir = 0;
int   g_persen   = 0;
float g_beratKg  = -999.0;
float beratTerakhirValid = -999.0;

// ==========================================
// TERAPKAN STATUS AKTUATOR
// ==========================================
void terapkanAktuator() {
  digitalWrite(pinRelayPompa, pompaMenyala ? RELAY_ON : RELAY_OFF);
  servoKatup.write(katupTerbuka ? sudutBuka : sudutTutup);
}

// ==========================================
// KONTROL LEWAT SERIAL MONITOR
// ==========================================
void cekPerintahSerial() {
  if (!Serial.available()) return;

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  cmd.toLowerCase();

  if (cmd == "auto" || cmd == "otomatis") {
    modeManual = false;
    Serial.println("[MODE] Diubah ke OTOMATIS");
  } else if (cmd == "manual") {
    modeManual = true;
    Serial.println("[MODE] Diubah ke MANUAL");
  } else if (cmd == "pompa on") {
    modeManual = true;
    pompaMenyala = true;
    terapkanAktuator();
    Serial.println("[MANUAL] Pompa MENYALA");
  } else if (cmd == "pompa off") {
    modeManual = true;
    pompaMenyala = false;
    terapkanAktuator();
    Serial.println("[MANUAL] Pompa MATI");
  } else if (cmd == "katup buka") {
    modeManual = true;
    katupTerbuka = true;
    terapkanAktuator();
    Serial.println("[MANUAL] Katup TERBUKA");
  } else if (cmd == "katup tutup") {
    modeManual = true;
    katupTerbuka = false;
    terapkanAktuator();
    Serial.println("[MANUAL] Katup TERTUTUP");
  }
}

// ==========================================
// BACA KONTROL DARI FIREBASE (OPSIONAL)
// ==========================================
void cekKontrolFirebase() {
  if (WiFi.status() != WL_CONNECTED) return;

  if (Firebase.getString(firebaseKontrol, String(PATH_KONTROL) + "/mode")) {
    String modeStr = firebaseKontrol.stringData();
    modeStr.toLowerCase();
    if (modeStr == "manual") {
      modeManual = true;
    } else if (modeStr == "auto" || modeStr == "otomatis") {
      modeManual = false;
    }
  }

  if (modeManual) {
    if (Firebase.getBool(firebaseKontrol, String(PATH_KONTROL) + "/pompa")) {
      pompaMenyala = firebaseKontrol.boolData();
    }
    if (Firebase.getBool(firebaseKontrol, String(PATH_KONTROL) + "/katupTerbuka")) {
      katupTerbuka = firebaseKontrol.boolData();
    }
    terapkanAktuator();
  }
}

// ==========================================
// WIFI
// ==========================================
void sambungWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Menghubungkan ke Wi-Fi");

  unsigned long mulai = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - mulai < 15000) {
    Serial.print(".");
    delay(500);
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[Wi-Fi] Terhubung!");
    Serial.print("[Wi-Fi] IP Address ESP32: ");
    Serial.println(WiFi.localIP());
    // Waktu NTP, WITA = UTC+8
    configTime(8 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  } else {
    Serial.println("\n[Wi-Fi] GAGAL (sistem tetap jalan offline)");
  }
}

void jagaWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  if (millis() - waktuCekWiFi < 15000) return;
  waktuCekWiFi = millis();
  Serial.println("[Wi-Fi] Putus, mencoba sambung ulang...");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

// ==========================================
// KIRIM KE FIREBASE
// ==========================================
void kirimStatus() {
  if (WiFi.status() != WL_CONNECTED) {
    firebaseTerakhirOk = false;
    firebasePesan = "GAGAL (WiFi tidak terhubung)";
    return;
  }

  FirebaseJson json;
  json.set("mode", modeManual ? "MANUAL" : "OTOMATIS");
  json.set("nilaiAir", g_nilaiAir);
  json.set("persenAir", g_persen);
  json.set("pompa", pompaMenyala);
  if (g_beratKg != -999.0) {
    json.set("beratPakanKg", g_beratKg);
  }
  json.set("katupTerbuka", katupTerbuka);
  json.set("hx711", hx711Siap);
  json.set("rssi", WiFi.RSSI());
  json.set("uptimeDetik", (int)(millis() / 1000));

  time_t sekarang = time(nullptr);
  if (sekarang > 1700000000) {
    json.set("waktu", (int)sekarang);
  }

  if (Firebase.setJSON(firebaseData, PATH_DATA, json)) {
    firebaseTerakhirOk = true;
    firebasePesan = "BERHASIL terkirim";
  } else {
    firebaseTerakhirOk = false;
    firebasePesan = String("GAGAL: ") + firebaseData.errorReason();
  }

  Serial.print("[HTTP/Firebase] ");
  Serial.println(firebasePesan);
}

// ==========================================
// MEMBACA SENSOR AIR
// ==========================================
int bacaWaterLevel() {
  long total = 0;
  for (int i = 0; i < 10; i++) {
    total += analogRead(pinWaterLevel);
    delay(5);
  }
  return total / 10;
}

// ==========================================
// INISIALISASI HX711
// ==========================================
void inisialisasiHX711() {
  scale.begin(pinDT, pinSCK);
  scale.set_scale(calibrationFactor);

  Serial.println("Memeriksa HX711...");

  unsigned long mulai = millis();
  while (!scale.is_ready() && millis() - mulai < 5000) {
    delay(100);
  }

  if (scale.is_ready()) {
    scale.tare();
    hx711Siap = true;
    Serial.println("HX711 SIAP");
  } else {
    hx711Siap = false;
    Serial.println("HX711 BELUM SIAP");
  }
}

// ==========================================
// TAMPILKAN STATUS DI SERIAL MONITOR
// ==========================================
void tampilkanStatus(int nilaiAir, int persen, float beratKg) {
  Serial.println("--------------------------------");

  Serial.print("Mode          : ");
  Serial.println(modeManual ? "MANUAL" : "OTOMATIS");

  Serial.print("Nilai ADC air : ");
  Serial.println(nilaiAir);

  Serial.print("Level air     : ");
  Serial.print(persen);
  Serial.println(" %");

  Serial.print("Pompa         : ");
  Serial.println(pompaMenyala ? "MENYALA" : "MATI");

  Serial.print("Berat pakan   : ");
  if (beratKg != -999.0) {
    Serial.print(beratKg, 3);
    Serial.println(" kg");
  } else {
    Serial.println("TIDAK TERBACA");
  }

  Serial.print("Katup pakan   : ");
  Serial.println(katupTerbuka ? "TERBUKA" : "TERTUTUP");

  Serial.print("HX711         : ");
  Serial.println(hx711Siap ? "SIAP" : "BELUM TERDETEKSI");

  Serial.print("WiFi          : ");
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("TERHUBUNG (");
    Serial.print(WiFi.RSSI());
    Serial.println(" dBm)");
  } else {
    Serial.println("TERPUTUS");
  }

  Serial.print("Firebase      : ");
  Serial.println(firebasePesan);
}

// ==========================================
// SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  delay(500);

  analogReadResolution(12);
  analogSetPinAttenuation(pinWaterLevel, ADC_11db);

  digitalWrite(pinRelayPompa, RELAY_OFF);
  pinMode(pinRelayPompa, OUTPUT);
  digitalWrite(pinRelayPompa, RELAY_OFF);

  ESP32PWM::allocateTimer(0);
  servoKatup.setPeriodHertz(50);
  servoKatup.attach(pinServo, 500, 2400);
  servoKatup.write(sudutTutup);

  Serial.println("================================");
  Serial.println("SISTEM PETERNAKAN BEBEK (ESP32)");
  Serial.println("================================");

  inisialisasiHX711();
  sambungWiFi();

  // Konfigurasi Firebase (sama seperti contoh DHT11)
  config.host = FIREBASE_HOST;
  config.signer.tokens.legacy_token = FIREBASE_AUTH;

  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);

  Serial.println("Sistem dimulai.");
}

// ==========================================
// LOOP
// ==========================================
void loop() {

  jagaWiFi();
  cekPerintahSerial();
  cekKontrolFirebase();

  // 1. SENSOR WATER LEVEL
  int nilaiAir = bacaWaterLevel();
  int persen = map(nilaiAir, nilaiKering, nilaiPenuh, 0, 100);
  persen = constrain(persen, 0, 100);

  // 2. PERIKSA HX711 BERKALA
  if (!hx711Siap && millis() - waktuCekHX711 >= intervalCekHX711) {
    waktuCekHX711 = millis();
    if (scale.is_ready()) {
      scale.tare();
      hx711Siap = true;
      Serial.println("HX711 BERHASIL TERDETEKSI");
    }
  }

  // 3. MEMBACA BERAT PAKAN
  float beratKg = beratTerakhirValid;
  if (hx711Siap && scale.is_ready()) {
    float bacaan = scale.get_units(3);
    if (!isnan(bacaan) && bacaan >= -0.50 && bacaan <= 12.0) {
      beratKg = bacaan;
      beratTerakhirValid = bacaan;
    }
  }

  // 4. KENDALI OTOMATIS vs MANUAL
  if (!modeManual) {
    // Kendali pompa otomatis
    if (persen <= batasAirRendah) {
      pompaMenyala = true;
    } else if (persen >= batasAirBerhenti) {
      pompaMenyala = false;
    }

    // Kendali servo katup pakan otomatis
    if (beratKg != -999.0) {
      if (beratKg < batasBeratBuka && !katupTerbuka) {
        katupTerbuka = true;
      } else if (beratKg >= batasBeratTutup && katupTerbuka) {
        katupTerbuka = false;
      }
    }

    terapkanAktuator();
  }

  // Simpan data terakhir untuk Firebase
  g_nilaiAir = nilaiAir;
  g_persen   = persen;
  g_beratKg  = beratKg;

  // 5. TAMPILKAN STATUS DI SERIAL MONITOR
  if (millis() - waktuKirim >= intervalKirim) {
    waktuKirim = millis();
    tampilkanStatus(nilaiAir, persen, beratKg);
  }

  // 6. KIRIM KE FIREBASE
  if (millis() - waktuFirebase >= intervalFirebase) {
    waktuFirebase = millis();
    kirimStatus();
  }

  delay(100);
}