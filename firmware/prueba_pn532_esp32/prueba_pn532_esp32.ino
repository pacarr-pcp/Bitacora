// Log SIMET v2 - Prueba del lector PN532 (módulo rojo V3) con ESP32
// Placa: NodeMCU-32S (ESP32). Monitor serie a 115200 baudios.
//
// Qué hace:
//   1. Busca dispositivos I2C y dice si encuentra el PN532 (dirección 0x24).
//   2. Lee la versión del chip del PN532 (si responde, el lector está bien conectado).
//   3. Cada vez que acercas un tag o tarjeta de 13,56 MHz, muestra su UID.
//
// No necesita instalar librerías: habla con el PN532 directamente por I2C.
// No necesita el pin IRQ: pregunta al módulo si ya tiene respuesta.
//
// Conexiones (cables del lado superior del módulo):
//   PN532 SDA -> P21      PN532 SCL -> P22
//   PN532 GND -> GND      PN532 VCC -> 3,3 V (riel de 3,3 V o pin 3V3)
//   Interruptores DIP del módulo para I2C: el 1 hacia ON, el 2 hacia el lado contrario (OFF).
//   Los pines del costado derecho (SCK, MISO, MOSI, SS, IRQ, RSTO) no se conectan.
//
// Si no responde: revisa los interruptores DIP, que SDA y SCL no estén cambiados,
// y que el GND del módulo esté unido al de la placa.

#include <Wire.h>

#define PIN_SDA     21
#define PIN_SCL     22
#define PN532_ADDR  0x24

uint8_t buf[40];   // última lectura del módulo: buf[0] es el estado, el resto es la trama

// ---------------------------------------------------------------------------
// Comunicación con el PN532 por I2C
// ---------------------------------------------------------------------------

// Envía un comando. datos[0] es el código del comando y el resto sus parámetros.
bool enviarComando(const uint8_t* datos, uint8_t n) {
  uint8_t largo = n + 1;      // los datos más el byte 0xD4 (dirección de la trama)
  uint8_t suma = 0xD4;
  Wire.beginTransmission(PN532_ADDR);
  Wire.write((uint8_t)0x00);
  Wire.write((uint8_t)0x00);
  Wire.write((uint8_t)0xFF);
  Wire.write(largo);
  Wire.write((uint8_t)(~largo + 1));
  Wire.write((uint8_t)0xD4);
  for (uint8_t i = 0; i < n; i++) {
    Wire.write(datos[i]);
    suma += datos[i];
  }
  Wire.write((uint8_t)(~suma + 1));
  Wire.write((uint8_t)0x00);
  return Wire.endTransmission() == 0;
}

// Pregunta al módulo si ya tiene una respuesta lista (bit 0 del byte de estado).
bool esperarListo(unsigned long ms) {
  unsigned long inicio = millis();
  while (millis() - inicio < ms) {
    if (Wire.requestFrom((int)PN532_ADDR, 1) == 1) {
      if (Wire.read() & 0x01) return true;
    }
    delay(5);
  }
  return false;
}

// Lee hasta n bytes y los deja en buf.
int leerBytes(uint8_t n) {
  Wire.requestFrom((int)PN532_ADDR, (int)n);
  int i = 0;
  while (Wire.available() && i < (int)sizeof(buf)) buf[i++] = Wire.read();
  return i;
}

// Envía un comando y espera su respuesta. Devuelve la posición de buf donde empiezan
// los datos de la respuesta, o -1 si falló.
int comando(const uint8_t* datos, uint8_t n, unsigned long esperaMs) {
  if (!enviarComando(datos, n)) return -1;

  if (!esperarListo(100)) return -1;           // confirmación (ACK)
  leerBytes(7);
  if (buf[1] != 0x00 || buf[2] != 0x00 || buf[3] != 0xFF || buf[4] != 0x00 || buf[5] != 0xFF) return -1;

  if (!esperarListo(esperaMs)) return -1;      // respuesta
  leerBytes(32);
  // buf: [0]=estado, [1..3]=00 00 FF, [4]=largo, [5]=control, [6]=D5, [7]=comando+1, [8...]=datos
  if (buf[1] != 0x00 || buf[2] != 0x00 || buf[3] != 0xFF) return -1;
  if (buf[6] != 0xD5 || buf[7] != (uint8_t)(datos[0] + 1)) return -1;
  return 8;
}

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------

String aHex(const uint8_t* d, uint8_t n) {
  String s = "";
  for (uint8_t i = 0; i < n; i++) {
    if (i) s += ':';
    if (d[i] < 16) s += '0';
    s += String(d[i], HEX);
  }
  s.toUpperCase();
  return s;
}

// Adivina el tipo de tag según el byte SAK que informa.
const char* tipoDeTag(uint8_t sak) {
  if (sak == 0x08) return "MIFARE Classic 1K (los del kit)";
  if (sak == 0x18) return "MIFARE Classic 4K";
  if (sak == 0x00) return "NTAG / Ultralight (sirven para grabar el enlace)";
  if (sak & 0x20)  return "ISO 14443-4 (DESFire o tarjeta bancaria)";
  return "otro";
}

bool escanearI2C() {
  bool hayPN532 = false;
  int total = 0;
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  encontrado: 0x%02X%s\n", a, a == PN532_ADDR ? "   <- PN532" : "");
      if (a == PN532_ADDR) hayPN532 = true;
      total++;
    }
  }
  if (total == 0) Serial.println("  ningún dispositivo I2C");
  return hayPN532;
}

// ---------------------------------------------------------------------------

String ultimoUID = "";
int fallas = 0;

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println();
  Serial.println("=== Prueba del lector PN532 ===");

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);       // 100 kHz: el PN532 va más seguro a baja velocidad
  Wire.setTimeOut(200);

  Serial.println("Buscando dispositivos I2C...");
  bool hay = escanearI2C();
  if (!hay) {                  // la primera vez el PN532 puede estar dormido: reintenta
    delay(300);
    Serial.println("Reintentando...");
    hay = escanearI2C();
  }
  if (!hay) {
    Serial.println("NO se encontró el PN532. Revisa:");
    Serial.println("  - interruptores DIP: el 1 hacia ON y el 2 hacia OFF (modo I2C)");
    Serial.println("  - SDA en P21 y SCL en P22 (no cambiados)");
    Serial.println("  - VCC y GND del módulo (debe encenderse el LED PWR)");
    Serial.println("Se seguirá intentando igualmente.");
  }

  // Versión del chip
  uint8_t cmdVersion[] = { 0x02 };
  int r = comando(cmdVersion, 1, 500);
  if (r >= 0) {
    Serial.printf("PN5%02X, firmware %d.%d\n", buf[r], buf[r + 1], buf[r + 2]);
  } else {
    Serial.println("El PN532 no respondió a la consulta de versión.");
  }

  // Modo normal (sin tarjeta SAM)
  uint8_t cmdSam[] = { 0x14, 0x01, 0x14, 0x01 };
  comando(cmdSam, 4, 500);

  // Cada búsqueda de tag intenta solo 2 veces y vuelve, para no quedarse esperando
  uint8_t cmdReintentos[] = { 0x32, 0x05, 0xFF, 0x01, 0x02 };
  comando(cmdReintentos, 5, 500);

  Serial.println("Listo. Acerca un tag o tarjeta de 13,56 MHz al marco del módulo (1 a 3 cm).");
}

void loop() {
  // Buscar un tag tipo A (los MIFARE y NTAG), como máximo uno a la vez
  uint8_t cmdBuscar[] = { 0x4A, 0x01, 0x00 };
  int r = comando(cmdBuscar, 3, 500);

  if (r < 0) {
    fallas++;
    if (fallas == 10) Serial.println("El PN532 no responde. Revisa interruptores DIP, cables SDA/SCL y alimentación.");
    delay(300);
    return;
  }
  fallas = 0;

  uint8_t cantidad = buf[r];
  if (cantidad >= 1) {
    // buf[r+1]=número de tag, [r+2..r+3]=ATQA, [r+4]=SAK, [r+5]=largo del UID, [r+6...]=UID
    uint8_t sak = buf[r + 4];
    uint8_t largoUid = buf[r + 5];
    if (largoUid > 0 && largoUid <= 10 && r + 6 + largoUid <= (int)sizeof(buf)) {
      String uid = aHex(&buf[r + 6], largoUid);
      if (uid != ultimoUID) {
        ultimoUID = uid;
        Serial.println();
        Serial.println("Tag detectado");
        Serial.println("  UID:  " + uid + "  (" + String(largoUid) + " bytes)");
        Serial.printf("  SAK:  0x%02X  ->  %s\n", sak, tipoDeTag(sak));
      }
    }
  } else if (ultimoUID != "") {
    Serial.println("Tag retirado.");
    ultimoUID = "";
  }

  delay(150);
}
