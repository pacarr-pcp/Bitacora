// Log SIMET v2 - Prueba del radio HC-12 (puente serie)
// Placa: Arduino Nano. Sirve para probar un HC-12 sin el resto del sistema.
//
// Conexiones (iguales al nodo de área):
//   HC-12: VCC -> 5V, GND -> GND,
//          TXD del HC-12 -> D10 del Nano (el Nano RECIBE por D10)
//          RXD del HC-12 <- D11 del Nano (el Nano TRANSMITE por D11), con 1 kΩ o divisor 1k/2k
//   SET sin conectar (para probar comandos AT, conéctalo con un cable a GND)
//
// Uso:
//  1) Prueba de comandos AT (verifica que el módulo y el cableado funcionan):
//     - Une SET con GND.
//     - Abre el Monitor Serie a 9600 baudios, "Sin ajuste de fin de línea".
//     - Escribe AT y envía: debe responder OK.
//     - Escribe AT+RX: muestra la configuración (debe verse B9600, C001, FU3).
//     - Desconecta SET de GND para volver al modo normal.
//  2) Prueba de radio entre dos módulos:
//     - En un Nano pon ENVIAR_PRUEBA en true y alimentarlo (USB o cargador).
//     - En el otro Nano deja false, conéctalo al PC y mira el Monitor Serie:
//       debe aparecer "hola" cada 3 segundos.

#include <SoftwareSerial.h>

#define ENVIAR_PRUEBA true   // true en el Nano que solo envía

#define PIN_RADIO_RX 10       // recibe lo que sale por TXD del HC-12
#define PIN_RADIO_TX 11       // envía hacia RXD del HC-12

SoftwareSerial radio(PIN_RADIO_RX, PIN_RADIO_TX);
unsigned long ultimoEnvio = 0;
unsigned long contador = 0;

void setup() {
  Serial.begin(9600);
  radio.begin(9600);
  Serial.println(F("Puente HC-12 listo (9600 baudios)."));
}

void loop() {
  while (Serial.available()) radio.write(Serial.read());   // PC -> radio
  while (radio.available()) Serial.write(radio.read());    // radio -> PC

  if (ENVIAR_PRUEBA && millis() - ultimoEnvio >= 3000) {
    ultimoEnvio = millis();
    radio.print(F("hola "));
    radio.println(++contador);
  }
}
