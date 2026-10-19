// Log SIMET v2 - Prueba del radio HC-12 en la NodeMCU (puente serie)
// Placa: NodeMCU 1.0 (ESP-12E Module). Sin Wi-Fi ni matrices: solo prueba el radio.
//
// Conexiones:
//   HC-12: VCC -> VIN (5 V), GND -> GND (común con la NodeMCU)
//          TXD del HC-12 -> D1 de la NodeMCU (la NodeMCU RECIBE por D1)
//          RXD del HC-12 <- D2 de la NodeMCU (la NodeMCU TRANSMITE por D2)
//          SET sin conectar
//   No uses los pines marcados TX y RX de la NodeMCU (son los del USB).
//
// Uso (Monitor Serie a 115200 baudios):
//   - Todo lo que llegue por radio se muestra en el Monitor Serie.
//   - Cada 3 s la NodeMCU envía "central N" por radio.
//   - En el Nano de la prueba (prueba_hc12.ino) con ENVIAR_PRUEBA = true,
//     aquí deben aparecer los mensajes "hola N".

#include <SoftwareSerial.h>

SoftwareSerial radio(D1, D2);   // (pin que recibe, pin que transmite)
unsigned long ultimoEnvio = 0;
unsigned long contador = 0;

void setup() {
  Serial.begin(115200);
  radio.begin(9600);
  Serial.println();
  Serial.println("Prueba HC-12 en NodeMCU lista (radio a 9600 baudios).");
}

void loop() {
  while (radio.available()) {
    char c = radio.read();
    Serial.write(c);
  }
  while (Serial.available()) radio.write(Serial.read());

  if (millis() - ultimoEnvio >= 3000) {
    ultimoEnvio = millis();
    radio.print("central ");
    radio.println(++contador);
  }
}
