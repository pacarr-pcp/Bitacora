// Log SIMET v2 - Central de la oficina
// Placa: NodeMCU 1.0 (ESP-12E Module)
//
// Cada 30 s consulta a la app si hay una llamada desde portería. Si la hay:
//   - suena el buzzer durante 3 s
//   - las matrices muestran "PORTERIA" hasta que se presione el pulsador
// Al presionar el pulsador avisa a la app que la llamada fue atendida.
// En reposo muestra la hora de Chile (HH:MM, con los dos puntos parpadeando), tomada
// de internet por NTP.
//
// Radio (HC-12): recibe el botón de emergencia de los Arduino Nano de cada área
// (firmware/nodo_area). Al recibir "E:<n>" responde "A:<n>" (confirmación), hace sonar
// el buzzer 3 s y muestra "EMERGENCIA AREA <n>" hasta presionar el pulsador.
//
// Conexiones:
//   Matrices MAX7219 (4 en cadena): DIN -> D7, CLK -> D5, CS -> D4, VCC -> VIN, GND -> GND
//   Buzzer PASIVO: D6 -> resistencia 100 Ω -> buzzer (+); buzzer (-) -> GND. Suena con tone().
//                  (Si es de mucha potencia, usa un transistor NPN como antes.)
//   Pulsador: entre D3 y GND  (no presionarlo mientras se enciende la placa)
//   HC-12: VCC -> VIN (5V, con condensador 470-1000 uF), GND -> GND,
//          TXD del HC-12 -> D1 de la NodeMCU (RECIBE), RXD del HC-12 <- D2 (TRANSMITE)
//
// Antes de subir: copia secrets.example.h como secrets.h y completa el Wi-Fi.
// Librerías: MD_Parola (instala también MD_MAX72XX). Soporte de placa: esp8266.

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <SoftwareSerial.h>
#include <time.h>
#include <TZ.h>
#include <SPI.h>
#include <MD_Parola.h>
#include <MD_MAX72xx.h>
#include "secrets.h"

// --- Matrices ---
#define TIPO_MODULO MD_MAX72XX::FC16_HW   // el mismo que funcionó en la prueba
#define NUM_MODULOS 4
#define PIN_CS      D4
#define BRILLO      3                     // 0 a 15

// --- Pines ---
#define PIN_BUZZER  D6
#define PIN_BOTON   D3

// --- Radio HC-12 (9600 baudios, canal 1: valores de fábrica) ---
#define PIN_RADIO_RX D1   // recibe lo que sale por TXD del HC-12
#define PIN_RADIO_TX D2   // envía hacia RXD del HC-12
#define NUM_AREAS    3
// Nombres que se muestran en las matrices (solo MAYÚSCULAS, sin tildes). Índice = número de área.
const char* NOMBRE_AREA[NUM_AREAS + 1] = { "", "SOLE", "TRACCION", "TALLER" };

// --- Tiempos ---
const unsigned long INTERVALO_CONSULTA_MS = 30000;  // cada cuánto se pregunta a la app
const unsigned long DURACION_PITIDO_MS    = 3000;   // duración del aviso sonoro
const unsigned int  FRECUENCIA_BUZZER     = 2500;   // Hz (los buzzers pasivos suenan más fuerte cerca de 2-4 kHz)
const unsigned long CICLO_PITIDO_MS       = 300;    // pitido intermitente: mitad sonando, mitad en silencio
const unsigned long ANTIREBOTE_MS         = 50;
const unsigned long IGNORAR_REPETIDOS_MS  = 10000;  // tras silenciar, ignora reenvíos del mismo botón

MD_Parola pantalla = MD_Parola(TIPO_MODULO, PIN_CS, NUM_MODULOS);
SoftwareSerial radio(PIN_RADIO_RX, PIN_RADIO_TX);

enum Estado { REPOSO, ALARMA };
Estado estado = REPOSO;

String idActual = "";          // llamada de portería que está sonando
bool porteriaActiva = false;
uint8_t mascaraAreas = 0;      // bit n encendido = emergencia activa en el área n
unsigned long ignorarHasta[NUM_AREAS + 1] = {0};
char textoAlarma[96] = "";     // texto que se desplaza en las matrices
String lineaRadio = "";
String ultimoIdAtendido = "";  // para no volver a sonar por la misma llamada
unsigned long ultimaConsulta = 0;
unsigned long finPitido = 0;
bool pitando = false;

// --- Reloj ---
char textoHora[8] = "--:--";
int segundoMostrado = -1;   // -1 fuerza redibujar la hora

// ---------------------------------------------------------------------------
// Red
// ---------------------------------------------------------------------------

void conectarWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Conectando a Wi-Fi");
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println(WiFi.status() == WL_CONNECTED ? " conectado" : " sin conexión");
}

// Hace un GET a la app y devuelve el texto de respuesta ("" si falla).
String pedir(const String& accion) {
  if (WiFi.status() != WL_CONNECTED) return "";
  WiFiClientSecure cliente;
  cliente.setInsecure();                       // sin validar el certificado (simple)
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);  // Apps Script redirige
  http.useHTTP10(true);                        // respuesta simple, sin trozos (más fiable con Google)
  http.setTimeout(10000);
  String respuesta = "";
  if (http.begin(cliente, String(WEBAPP_URL) + "?accion=" + accion)) {
    int codigo = http.GET();
    if (codigo == 200) respuesta = http.getString();
    else Serial.printf("HTTP %d (%s), memoria libre: %u\n", codigo, http.errorToString(codigo).c_str(), ESP.getFreeHeap());
    http.end();
  }
  respuesta.trim();
  return respuesta;
}

void avisarAtendida(const String& id) {
  String r = pedir("atender&id=" + id);
  Serial.println(r == "OK" ? "Llamada marcada como atendida" : "No se pudo avisar (se reintentará)");
}

// ---------------------------------------------------------------------------
// Reloj
// ---------------------------------------------------------------------------

// Dibuja la hora una vez por segundo. Muestra "--:--" mientras no esté sincronizada.
void mostrarHora() {
  time_t ahora = time(nullptr);
  bool sincronizada = ahora > 1700000000;           // antes de sincronizar es ~1970
  struct tm* t = localtime(&ahora);
  int segundo = sincronizada ? t->tm_sec : 0;
  if (segundo == segundoMostrado) return;
  segundoMostrado = segundo;

  if (sincronizada) {
    snprintf(textoHora, sizeof(textoHora), "%02d%c%02d", t->tm_hour, (segundo % 2 == 0) ? ':' : ' ', t->tm_min);
  } else {
    strcpy(textoHora, "--:--");
  }
  pantalla.displayText(textoHora, PA_CENTER, 25, 0, PA_PRINT, PA_NO_EFFECT);
  pantalla.displayAnimate();
}

// ---------------------------------------------------------------------------
// Alarma (portería y/o emergencias de áreas)
// ---------------------------------------------------------------------------

void reconstruirTexto() {
  String t = "";
  if (mascaraAreas) {
    t = "EMERGENCIA ";
    bool primero = true;
    for (int a = 1; a <= NUM_AREAS; a++) {
      if (!(mascaraAreas & (1 << a))) continue;
      if (!primero) t += " Y ";
      t += NOMBRE_AREA[a];
      primero = false;
    }
  }
  if (porteriaActiva) {
    if (t.length()) t += " - ";
    t += "PORTERIA";
  }
  t.toCharArray(textoAlarma, sizeof(textoAlarma));
}

// Se llama cada vez que aparece un aviso nuevo: pitido de 3 s y texto en movimiento.
void actualizarAlarma() {
  reconstruirTexto();
  estado = ALARMA;
  finPitido = millis() + DURACION_PITIDO_MS;
  pitando = true;
  pantalla.displayClear();
  pantalla.displayScroll(textoAlarma, PA_LEFT, PA_SCROLL_LEFT, 40);
  Serial.println(String("ALARMA: ") + textoAlarma);
}

void detenerAlarma() {
  bool eraPorteria = porteriaActiva;
  String id = idActual;
  unsigned long ahora = millis();
  for (int a = 1; a <= NUM_AREAS; a++)
    if (mascaraAreas & (1 << a)) ignorarHasta[a] = ahora + IGNORAR_REPETIDOS_MS;
  mascaraAreas = 0;
  porteriaActiva = false;

  pitando = false;
  noTone(PIN_BUZZER);
  pantalla.displayClear();
  segundoMostrado = -1;   // redibuja la hora de inmediato
  estado = REPOSO;
  Serial.println("Alarma detenida");

  if (eraPorteria) {
    ultimoIdAtendido = id;
    avisarAtendida(id);
  }
}

// ---------------------------------------------------------------------------
// Radio
// ---------------------------------------------------------------------------

void procesarLineaRadio(String linea) {
  linea.trim();
  Serial.println("Radio recibido: [" + linea + "]");   // depuración: todo lo que llega por radio
  if (!linea.startsWith("E:")) return;
  int area = linea.substring(2).toInt();
  if (area < 1 || area > NUM_AREAS) return;
  Serial.println("Radio: emergencia del área " + String(area));

  radio.print("A:");          // confirmación: el nodo deja de reintentar
  radio.print(area);
  radio.print("\n");

  if (millis() < ignorarHasta[area]) return;     // reenvío tardío de una emergencia ya silenciada
  if (mascaraAreas & (1 << area)) return;        // ya está sonando
  mascaraAreas |= (1 << area);
  actualizarAlarma();
}

void leerRadio() {
  while (radio.available()) {
    char c = radio.read();
    if (c == '\n') {
      procesarLineaRadio(lineaRadio);
      lineaRadio = "";
    } else if (c != '\r' && lineaRadio.length() < 20) {
      lineaRadio += c;
    } else if (lineaRadio.length() >= 20) {
      lineaRadio = "";       // basura: descarta
    }
  }
}

bool botonPresionado() {
  if (digitalRead(PIN_BOTON) != LOW) return false;
  delay(ANTIREBOTE_MS);
  return digitalRead(PIN_BOTON) == LOW;
}

// ---------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BUZZER, OUTPUT);
  noTone(PIN_BUZZER);
  pinMode(PIN_BOTON, INPUT_PULLUP);

  radio.begin(9600);

  pantalla.begin();
  pantalla.setIntensity(BRILLO);
  pantalla.displayClear();

  configTime(TZ_America_Santiago, "pool.ntp.org", "time.google.com");  // hora de Chile, con cambio de horario
  conectarWifi();
  ultimaConsulta = millis() - INTERVALO_CONSULTA_MS;  // consulta de inmediato al partir
}

void loop() {
  leerRadio();
  if (estado == REPOSO) {
    mostrarHora();
    if (millis() - ultimaConsulta >= INTERVALO_CONSULTA_MS) {
      ultimaConsulta = millis();
      if (WiFi.status() != WL_CONNECTED) {
        Serial.println("Sin Wi-Fi, reintentando...");
        WiFi.reconnect();
      } else {
        String r = pedir("estado");
        Serial.println("Estado: " + r);
        if (r.startsWith("SI:")) {
          String id = r.substring(3);
          if (id == ultimoIdAtendido) avisarAtendida(id);  // el aviso anterior no llegó
          else {
            idActual = id;
            porteriaActiva = true;
            actualizarAlarma();
          }
        }
      }
    }
  } else {  // ALARMA
    if (pitando) {
      if (millis() >= finPitido) {
        pitando = false;
        noTone(PIN_BUZZER);
      } else if ((millis() % CICLO_PITIDO_MS) < CICLO_PITIDO_MS / 2) {
        tone(PIN_BUZZER, FRECUENCIA_BUZZER);
      } else {
        noTone(PIN_BUZZER);
      }
    }
    if (pantalla.displayAnimate()) pantalla.displayReset();  // repite el texto
    if (botonPresionado()) detenerAlarma();
  }
}
