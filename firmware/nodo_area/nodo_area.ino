// Log SIMET v2 - Nodo de área (botón de emergencia por radio)
// Placa: Arduino Nano (Herramientas > Procesador: ATmega328P; si no sube, "Old Bootloader")
//
// Al presionar el botón envía por radio "E:<AREA_ID>" a la central de la oficina y espera
// la confirmación "A:<AREA_ID>". Si no llega, reintenta (hasta MAX_INTENTOS veces).
//   LED parpadeando rápido -> enviando
//   LED fijo 3 s           -> la central confirmó (ya está sonando en la oficina)
//   LED parpadea lento     -> NO hubo confirmación: vuelve a presionar
//
// IMPORTANTE: antes de subir a cada Nano, cambia AREA_ID (1, 2 o 3).
//
// Conexiones:
//   HC-12:  VCC -> 5V (con condensador 470-1000 uF entre VCC y GND), GND -> GND,
//           TXD del HC-12 -> D10 del Nano (el Nano RECIBE por D10)
//           RXD del HC-12 <- D11 del Nano (el Nano TRANSMITE por D11), con 1 kΩ en serie
//   Botón de emergencia: entre D2 y GND
//   LED:  D8 -> resistencia 220 Ω -> LED -> GND
// La antena en espiral va en el pad ANT del HC-12. No lo uses sin antena.

#include <SoftwareSerial.h>

#define AREA_ID 3                 // <-- 1, 2 o 3 según el área

#define PIN_RADIO_RX 10           // recibe lo que sale por TXD del HC-12
#define PIN_RADIO_TX 11           // envía hacia RXD del HC-12
#define PIN_BOTON    2
#define PIN_LED      8

const unsigned long ESPERA_CONFIRMACION_MS = 1200;  // cuánto espera cada vez
const int           MAX_INTENTOS           = 3;
const unsigned long ANTIREBOTE_MS          = 30;
const unsigned long BLOQUEO_MS             = 4000;  // evita reenvíos al mantener presionado

SoftwareSerial radio(PIN_RADIO_RX, PIN_RADIO_TX);

// Espera la confirmación "A:<AREA_ID>" por hasta 'ms' milisegundos, parpadeando el LED.
bool esperarConfirmacion(unsigned long ms) {
  String linea = "";
  unsigned long inicio = millis();
  while (millis() - inicio < ms) {
    digitalWrite(PIN_LED, ((millis() / 100) % 2) ? HIGH : LOW);   // parpadeo rápido
    while (radio.available()) {
      char c = radio.read();
      if (c == '\n') {
        linea.trim();
        if (linea == String("A:") + AREA_ID) return true;
        linea = "";
      } else if (c != '\r' && linea.length() < 20) {
        linea += c;
      } else if (linea.length() >= 20) {
        linea = "";
      }
    }
  }
  return false;
}

bool enviarEmergencia() {
  for (int intento = 1; intento <= MAX_INTENTOS; intento++) {
    while (radio.available()) radio.read();       // limpia lo que haya quedado
    radio.print("E:");
    radio.print(AREA_ID);
    radio.print("\n");
    if (esperarConfirmacion(ESPERA_CONFIRMACION_MS + random(0, 300))) return true;  // el azar evita choques entre áreas
  }
  return false;
}

void ledFijo(unsigned long ms) {
  digitalWrite(PIN_LED, HIGH);
  delay(ms);
  digitalWrite(PIN_LED, LOW);
}

void ledError() {
  for (int i = 0; i < 5; i++) {
    digitalWrite(PIN_LED, HIGH); delay(500);
    digitalWrite(PIN_LED, LOW);  delay(500);
  }
}

void setup() {
  pinMode(PIN_BOTON, INPUT_PULLUP);
  pinMode(PIN_LED, OUTPUT);
  randomSeed(analogRead(A0));
  radio.begin(9600);                  // valores de fábrica del HC-12: 9600 baudios, canal 1
  ledFijo(300);                       // parpadeo de arranque
}

void loop() {
  if (digitalRead(PIN_BOTON) == LOW) {
    delay(ANTIREBOTE_MS);
    if (digitalRead(PIN_BOTON) == LOW) {
      if (enviarEmergencia()) ledFijo(3000);
      else ledError();
      delay(BLOQUEO_MS);
    }
  }
}
