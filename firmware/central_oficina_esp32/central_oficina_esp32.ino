// Log SIMET v2 - Central de la oficina (versión ESP32)
// Placa: NodeMCU-32S (ESP-32S, equivalente a ESP32-WROOM-32). En el Arduino IDE: "NodeMCU-32S".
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
// el buzzer 3 s y muestra "EMERGENCIA <área>" hasta presionar el pulsador.
//
// Lector de tags (PN532 por I2C): al acercar un tag de 13,56 MHz muestra la sigla de la
// persona (3 letras), o "**" si el UID no está en la lista.
// La lista de UID y siglas se descarga de Bitácora (columnas F "UID" y G "Sigla" de la hoja
// Usuarios) al encender y cada 5 minutos, y se guarda en la memoria de la placa para
// funcionar sin internet.
// Hace falta la misma CLAVE_PLACA en secrets.h y en las propiedades del script de Apps Script.
// (Más adelante la marcación también se enviará a Bitácora.)
//
// Cambio de Wi-Fi sin recompilar: la placa prueba primero la red de secrets.h y, si no conecta,
// la última red guardada desde el portal. Para guardar una red nueva, mantén presionado el
// pulsador 3 segundos (con la central en reposo): la placa abre la red "SIMET-CENTRAL" (clave
// CLAVE_PORTAL de secrets.h) durante 3 minutos. Conéctate con el celular, elige la red de la
// oficina en la página que se abre y escribe su clave.
//
// Es el mismo programa de firmware/central_oficina (NodeMCU), portado a ESP32.
//
// Conexiones (los P23, P18... de la serigrafía son los números GPIO):
//   Matrices MAX7219 (4 en cadena): DIN -> P23, CLK -> P18, CS -> P5, VCC -> 5V, GND -> GND
//   Buzzer: módulo PASIVO "Low Level" (conduce cuando I/O está en LOW).
//           I/O -> P25, VCC -> 3V3 (de la placa o del riel de 3,3 V), GND -> GND.
//           Resistencia de 10 kΩ entre I/O y VCC del buzzer. En reposo el pin queda en HIGH
//           (silencio); para sonar se le envía un tono de 2500 Hz.
//   Pulsador: entre P27 y GND
//   HC-12: VCC -> 5V (con condensador 470-1000 uF), GND -> GND,
//          TXD del HC-12 -> P16 (RECIBE), RXD del HC-12 <- P17 (TRANSMITE)
//   PN532 (I2C, interruptores DIP: 1 en ON, 2 en OFF): SDA -> P21, SCL -> P22,
//          VCC -> 3,3 V, GND -> GND
//
// No usar: CLK, SD0..SD3 (memoria de la placa), RX y TX (USB).
//
// Antes de subir: copia secrets.example.h como secrets.h y completa el Wi-Fi.
// Librerías: MD_Parola (instala también MD_MAX72XX) y WiFiManager (de tzapu). El PN532 no
// necesita librería.
// Soporte de placa: "esp32 by Espressif" (sirve la versión 2.x o la 3.x).
// Con WiFiManager el programa crece: en Herramientas > Partition Scheme elige
// "Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)" para que quepa.
// Si al subir se queda en "Connecting...", mantén presionado el botón IO0 de la placa.

#include <WiFi.h>
#include <WiFiManager.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <HardwareSerial.h>
#include <Wire.h>
#include <Preferences.h>
#include <time.h>
#include <SPI.h>
#include <MD_Parola.h>
#include <MD_MAX72xx.h>
#include "secrets.h"

// --- Matrices (SPI por hardware: DIN = P23, CLK = P18, son los pines por defecto de la ESP32) ---
#define TIPO_MODULO MD_MAX72XX::FC16_HW   // el mismo que funcionó en la prueba
#define NUM_MODULOS 4
#define PIN_CS      5
#define BRILLO      3                     // 0 a 15

// --- Pines ---
#define PIN_BUZZER  25
#define PIN_BOTON   27

// --- Radio HC-12 (9600 baudios, canal 1: valores de fábrica) ---
#define PIN_RADIO_RX 16   // recibe lo que sale por TXD del HC-12
#define PIN_RADIO_TX 17   // envía hacia RXD del HC-12
#define NUM_AREAS    3
// Nombres que se muestran en las matrices (solo MAYÚSCULAS, sin tildes). Índice = número de área.
const char* NOMBRE_AREA[NUM_AREAS + 1] = { "", "SOLE", "TRACCION", "TALLER" };

// --- Lector PN532 (I2C) ---
#define PIN_SDA     21
#define PIN_SCL     22
#define PN532_ADDR  0x24

// Tags conocidos: se descargan de Bitácora (no se escriben aquí).
#define MAX_TAGS 100
struct TagConocido { char uid[32]; char nombre[28]; };
TagConocido tags[MAX_TAGS];
int numTags = 0;
Preferences memoria;               // guarda la última lista descargada (sobrevive a reinicios)

// --- Wi-Fi ---
#define NOMBRE_PORTAL "SIMET-CENTRAL"
const unsigned long ESPERA_CONEXION_MS = 15000;   // cuánto se espera a que conecte cada red
const unsigned long TIEMPO_PORTAL_S    = 180;     // el portal de configuración se cierra solo
const unsigned long PULSACION_LARGA_MS = 3000;    // cuánto hay que mantener el pulsador para abrirlo

// --- Hora de Chile (con cambio de horario de verano) ---
#define ZONA_HORARIA "<-04>4<-03>,M9.1.6/24,M4.1.6/24"

// --- Tiempos ---
const unsigned long INTERVALO_CONSULTA_MS = 30000;  // cada cuánto se pregunta a la app
const unsigned long DURACION_PITIDO_MS    = 3000;   // duración del aviso sonoro
const unsigned int  FRECUENCIA_BUZZER     = 2500;   // Hz (los buzzers pasivos suenan más fuerte cerca de 2-4 kHz)
const unsigned long CICLO_PITIDO_MS       = 300;    // pitido intermitente: mitad sonando, mitad en silencio
const unsigned long ANTIREBOTE_MS         = 50;
const unsigned long IGNORAR_REPETIDOS_MS  = 10000;  // tras silenciar, ignora reenvíos del mismo botón
const unsigned long INTERVALO_TAG_MS      = 300;    // cada cuánto se busca un tag
const unsigned long INTERVALO_LISTA_MS    = 300000; // cada cuánto se actualiza la lista de tags (5 min)
const unsigned long REINTENTO_LISTA_MS    = 60000;  // si falló la descarga, reintenta a este ritmo
const unsigned long RETIRO_TAG_MS         = 1500;   // sin ver el tag este tiempo = se retiró
const unsigned long DURACION_MENSAJE_TAG_MS = 2500; // cuánto se ve la sigla (o los asteriscos)
const unsigned long BIP_CONOCIDO_MS       = 150;
const unsigned long BIP_DESCONOCIDO_MS    = 500;

MD_Parola pantalla = MD_Parola(TIPO_MODULO, PIN_CS, NUM_MODULOS);
HardwareSerial& radio = Serial2;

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

// --- Wi-Fi guardado desde el portal ---
String redGuardada = "";           // red que se guardó desde el portal ("" = ninguna)
String claveGuardada = "";
bool probarGuardada = false;       // para alternar entre las dos redes al reintentar
unsigned long botonDesde = 0;      // desde cuándo está presionado el pulsador (pulsación larga)
bool esperarSoltar = false;        // tras silenciar una alarma, espera a soltar el pulsador

// --- Tags ---
uint8_t buf[40];                   // última lectura del PN532: buf[0] = estado, el resto = trama
String ultimoUID = "";             // tag que está puesto sobre el lector
unsigned long ultimaVezVisto = 0;
unsigned long ultimaBusqueda = 0;
int fallasLector = 0;
unsigned long ultimoLatidoLector = 0;
unsigned long proximaListaTags = 0;   // cuándo toca volver a descargar la lista
bool mensajeTagActivo = false;     // se está mostrando el nombre / "DESCONOCIDO"
char textoTag[32] = "";
bool bipActivo = false;
unsigned long finBip = 0;

// ---------------------------------------------------------------------------
// Buzzer pasivo con módulo "Low Level": conduce en LOW, así que en reposo el pin queda en
// HIGH fijo (silencio) y para sonar se le manda un tono. La ESP32 genera el tono con LEDC;
// la forma de llamarlo cambió entre la versión 2.x y la 3.x del soporte de placa.
// ---------------------------------------------------------------------------

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  #define BUZZER_NUEVA_API 1
#else
  #define BUZZER_NUEVA_API 0
  #define CANAL_BUZZER 0
#endif

bool buzzerSonando = false;

void iniciarBuzzer() {
  digitalWrite(PIN_BUZZER, HIGH);   // primero el nivel de silencio, luego salida
  pinMode(PIN_BUZZER, OUTPUT);
  buzzerSonando = false;
}

void sonarBuzzer(bool encendido) {
  if (encendido == buzzerSonando) return;   // solo actúa si cambia el estado
  buzzerSonando = encendido;
  if (encendido) {
#if BUZZER_NUEVA_API
    ledcAttach(PIN_BUZZER, FRECUENCIA_BUZZER, 8);
    ledcWrite(PIN_BUZZER, 128);             // 50 % = onda cuadrada
#else
    ledcSetup(CANAL_BUZZER, FRECUENCIA_BUZZER, 8);
    ledcAttachPin(PIN_BUZZER, CANAL_BUZZER);
    ledcWrite(CANAL_BUZZER, 128);
#endif
  } else {
#if BUZZER_NUEVA_API
    ledcDetach(PIN_BUZZER);
#else
    ledcDetachPin(PIN_BUZZER);
#endif
    pinMode(PIN_BUZZER, OUTPUT);
    digitalWrite(PIN_BUZZER, HIGH);         // silencio
  }
}

// Pitido corto sin bloquear el programa.
void bip(unsigned long ms) {
  sonarBuzzer(true);
  bipActivo = true;
  finBip = millis() + ms;
}

// ---------------------------------------------------------------------------
// Red
// ---------------------------------------------------------------------------

// Intenta conectar a una red y espera hasta ms milisegundos.
bool intentarWifi(const String& ssid, const String& clave, unsigned long ms) {
  if (ssid.length() == 0) return false;
  WiFi.begin(ssid.c_str(), clave.c_str());
  Serial.print("Conectando a Wi-Fi \"" + ssid + "\"");
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < ms) {
    delay(500);
    Serial.print(".");
  }
  bool ok = WiFi.status() == WL_CONNECTED;
  Serial.println(ok ? " conectado" : " sin conexión");
  return ok;
}

// Prueba la red de secrets.h y, si no conecta, la guardada desde el portal.
void conectarWifi() {
  WiFi.persistent(false);      // las redes las guardamos nosotros, no la librería de Wi-Fi
  WiFi.mode(WIFI_STA);

  memoria.begin("wifi", true);
  redGuardada = memoria.getString("ssid", "");
  claveGuardada = memoria.getString("clave", "");
  memoria.end();

  if (intentarWifi(WIFI_SSID, WIFI_PASS, ESPERA_CONEXION_MS)) return;
  if (redGuardada.length()) intentarWifi(redGuardada, claveGuardada, ESPERA_CONEXION_MS);
}

// Reintento sin esperar (se llama cada 30 s mientras no haya Wi-Fi): alterna entre las dos redes.
void reintentarWifi() {
  if (probarGuardada && redGuardada.length()) {
    Serial.println("Reintentando con la red guardada \"" + redGuardada + "\"");
    WiFi.begin(redGuardada.c_str(), claveGuardada.c_str());
  } else {
    Serial.println("Reintentando con la red de secrets.h");
    WiFi.begin(WIFI_SSID, WIFI_PASS);
  }
  probarGuardada = !probarGuardada;
}

void mostrarTextoFijo(const char* texto) {
  pantalla.displayClear();
  pantalla.displayText(texto, PA_CENTER, 25, 0, PA_PRINT, PA_NO_EFFECT);
  pantalla.displayAnimate();
}

// Abre la red "SIMET-CENTRAL" con una página para elegir el Wi-Fi. Bloquea hasta TIEMPO_PORTAL_S
// segundos; mientras tanto la central no atiende alarmas ni tags (el radio reintenta solo).
void abrirPortal() {
  Serial.println("Portal Wi-Fi abierto: red \"" NOMBRE_PORTAL "\", " + String(TIEMPO_PORTAL_S) + " s");
  bipActivo = false;
  sonarBuzzer(false);
  mensajeTagActivo = false;
  mostrarTextoFijo("WIFI");

  WiFiManager wm;
  wm.setConfigPortalTimeout(TIEMPO_PORTAL_S);
  wm.setTitle("SIMET - Central");
  bool conectado = wm.startConfigPortal(NOMBRE_PORTAL, CLAVE_PORTAL);

  if (conectado) {
    redGuardada = WiFi.SSID();
    claveGuardada = WiFi.psk();
    memoria.begin("wifi", false);
    memoria.putString("ssid", redGuardada);
    memoria.putString("clave", claveGuardada);
    memoria.end();
    Serial.println("Wi-Fi guardado: \"" + redGuardada + "\"");
    proximaListaTags = millis();           // actualiza la lista de tags apenas se pueda
  } else {
    Serial.println("Portal cerrado sin cambios");
    WiFi.mode(WIFI_STA);
    conectarWifi();                        // vuelve a las redes de siempre
  }
  pantalla.displayClear();
  segundoMostrado = -1;                    // redibuja la hora de inmediato
}

// Pulsación larga del pulsador (en reposo) = abrir el portal de configuración.
void revisarPulsacionLarga() {
  bool pulsado = digitalRead(PIN_BOTON) == LOW;
  if (esperarSoltar) {                     // acaba de silenciar una alarma: no cuenta hasta soltarlo
    if (!pulsado) esperarSoltar = false;
    return;
  }
  if (!pulsado) { botonDesde = 0; return; }
  if (botonDesde == 0) { botonDesde = millis(); return; }
  if (millis() - botonDesde >= PULSACION_LARGA_MS) {
    botonDesde = 0;
    abrirPortal();
    esperarSoltar = true;                  // si sigue presionado al volver, espera a que lo suelte
  }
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
    else Serial.printf("HTTP %d (%s), memoria libre: %u\n", codigo, http.errorToString(codigo).c_str(), (unsigned)ESP.getFreeHeap());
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
  mensajeTagActivo = false;     // la alarma pasa por encima de cualquier mensaje de tag
  bipActivo = false;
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
  sonarBuzzer(false);
  pantalla.displayClear();
  segundoMostrado = -1;   // redibuja la hora de inmediato
  estado = REPOSO;
  esperarSoltar = true;   // que mantener presionado el pulsador no abra el portal de Wi-Fi
  botonDesde = 0;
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
// Lector de tags PN532 (I2C, habla directo con el módulo, sin librería ni pin IRQ)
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

bool iniciarLector() {
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);       // 100 kHz: el PN532 va más seguro a baja velocidad
  Wire.setTimeOut(200);
  delay(300);                  // el PN532 puede estar todavía despertando

  uint8_t cmdVersion[] = { 0x02 };
  int r = comando(cmdVersion, 1, 500);
  if (r < 0) {
    delay(300);                // la primera vez puede estar dormido: reintenta
    r = comando(cmdVersion, 1, 500);
  }
  if (r < 0) {
    Serial.println("Lector PN532: NO responde (revisa interruptores DIP, SDA/SCL y alimentación)");
    return false;
  }
  Serial.printf("Lector PN5%02X, firmware %d.%d\n", buf[r], buf[r + 1], buf[r + 2]);

  uint8_t cmdSam[] = { 0x14, 0x01, 0x14, 0x01 };            // modo normal
  comando(cmdSam, 4, 500);
  uint8_t cmdReintentos[] = { 0x32, 0x05, 0xFF, 0x01, 0x02 };  // cada búsqueda intenta 2 veces y vuelve
  comando(cmdReintentos, 5, 500);
  return true;
}

// Devuelve el nombre del tag o nullptr si no está en la lista.
const char* buscarNombre(const String& uid) {
  for (int i = 0; i < numTags; i++) {
    if (uid == tags[i].uid) return tags[i].nombre;
  }
  return nullptr;
}

// Carga la lista desde el texto que entrega Bitácora ("OK" y luego líneas "UID;NOMBRE").
// Devuelve false (y no toca la lista actual) si el texto no empieza con "OK".
bool cargarTags(const String& texto) {
  if (!texto.startsWith("OK")) return false;
  numTags = 0;
  int pos = texto.indexOf('\n');
  while (pos >= 0 && pos + 1 < (int)texto.length() && numTags < MAX_TAGS) {
    int fin = texto.indexOf('\n', pos + 1);
    String linea = (fin < 0) ? texto.substring(pos + 1) : texto.substring(pos + 1, fin);
    linea.trim();
    int sep = linea.indexOf(';');
    if (sep > 0 && sep < (int)linea.length() - 1) {
      linea.substring(0, sep).toCharArray(tags[numTags].uid, sizeof(tags[numTags].uid));
      linea.substring(sep + 1).toCharArray(tags[numTags].nombre, sizeof(tags[numTags].nombre));
      numTags++;
    }
    pos = fin;
  }
  return true;
}

// Descarga la lista de Bitácora. Si falla, se queda con la que ya tenía.
bool actualizarTags() {
  String r = pedir(String("tags&clave=") + CLAVE_PLACA);
  if (r.length() == 0) {
    Serial.println("Tags: sin respuesta de Bitácora, se mantiene la lista actual (" + String(numTags) + ")");
    return false;
  }
  if (!cargarTags(r)) {
    Serial.println("Tags: Bitácora respondió: " + r.substring(0, 60));   // p. ej. "ERROR: clave incorrecta"
    return false;
  }
  Serial.printf("Tags: %d cargados desde Bitácora\n", numTags);
  if (r.length() <= 3500) {                  // límite de la memoria de la placa
    memoria.begin("tags", false);
    memoria.putString("lista", r);
    memoria.end();
  }
  return true;
}

// Al encender: carga la última lista guardada, para reconocer tags aunque no haya internet.
void cargarTagsGuardados() {
  memoria.begin("tags", true);
  String guardada = memoria.getString("lista", "");
  memoria.end();
  if (guardada.length() && cargarTags(guardada)) {
    Serial.printf("Tags: %d cargados desde la memoria de la placa\n", numTags);
  }
}

// Las siglas cortas se muestran fijas y centradas; un texto largo (nombre) pasa en movimiento.
void mostrarMensajeTag(const char* texto) {
  strncpy(textoTag, texto, sizeof(textoTag) - 1);
  textoTag[sizeof(textoTag) - 1] = '\0';
  mensajeTagActivo = true;
  pantalla.displayClear();
  if (strlen(textoTag) <= 5) {
    pantalla.displayText(textoTag, PA_CENTER, 25, DURACION_MENSAJE_TAG_MS, PA_PRINT, PA_NO_EFFECT);
  } else {
    pantalla.displayScroll(textoTag, PA_LEFT, PA_SCROLL_LEFT, 40);
  }
}

// Se llama una vez cada vez que se acerca un tag distinto.
void atenderTag(const String& uid) {
  const char* nombre = buscarNombre(uid);
  if (nombre) {
    Serial.println("Tag " + uid + " -> " + nombre);
    mostrarMensajeTag(nombre);
    bip(BIP_CONOCIDO_MS);
    // Más adelante: enviar la marcación a Bitácora (origen "central").
  } else {
    Serial.println("Tag " + uid + " -> desconocido");
    mostrarMensajeTag("**");
    bip(BIP_DESCONOCIDO_MS);
  }
}

// Busca un tag cada INTERVALO_TAG_MS (más espaciado si el lector no responde).
void revisarTag() {
  unsigned long intervalo = (fallasLector >= 5) ? 5000 : INTERVALO_TAG_MS;
  if (millis() - ultimaBusqueda < intervalo) return;
  ultimaBusqueda = millis();

  // Si el lector dejó de responder, intenta reiniciarlo en vez de seguir preguntando en vano.
  if (fallasLector >= 5) {
    if (iniciarLector()) {
      fallasLector = 0;
      Serial.println("Lector PN532 recuperado");
    }
    return;
  }

  uint8_t cmdBuscar[] = { 0x4A, 0x01, 0x00 };   // un tag tipo A (MIFARE, NTAG)
  int r = comando(cmdBuscar, 3, 300);
  if (r < 0) {
    fallasLector++;
    if (fallasLector == 5) {
      Serial.println("Lector PN532 sin respuesta: se reiniciará cada 5 s (revisa alimentación, cables SDA/SCL y que no haya metal bajo el módulo)");
    }
    return;
  }
  fallasLector = 0;

  // Latido: cada 30 s confirma que el lector responde aunque no haya ningún tag.
  if (millis() - ultimoLatidoLector >= 30000) {
    ultimoLatidoLector = millis();
    Serial.println("Lector activo (esperando tag)");
  }

  if (buf[r] >= 1) {
    // buf[r+1]=número de tag, [r+2..r+3]=ATQA, [r+4]=SAK, [r+5]=largo del UID, [r+6...]=UID
    uint8_t largoUid = buf[r + 5];
    if (largoUid > 0 && largoUid <= 10 && r + 6 + largoUid <= (int)sizeof(buf)) {
      String uid = aHex(&buf[r + 6], largoUid);
      ultimaVezVisto = millis();
      if (uid != ultimoUID) {
        ultimoUID = uid;
        atenderTag(uid);
      }
    }
  } else if (ultimoUID != "" && millis() - ultimaVezVisto > RETIRO_TAG_MS) {
    ultimoUID = "";          // se retiró: el próximo tag (o el mismo) vuelve a contar
  }
}

// ---------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);
  iniciarBuzzer();
  pinMode(PIN_BOTON, INPUT_PULLUP);

  radio.begin(9600, SERIAL_8N1, PIN_RADIO_RX, PIN_RADIO_TX);

  pantalla.begin();
  pantalla.setIntensity(BRILLO);
  pantalla.displayClear();

  iniciarLector();
  cargarTagsGuardados();

  configTzTime(ZONA_HORARIA, "pool.ntp.org", "time.google.com");  // hora de Chile, con cambio de horario
  conectarWifi();
  proximaListaTags = millis() + (actualizarTags() ? INTERVALO_LISTA_MS : REINTENTO_LISTA_MS);
  ultimaConsulta = millis() - INTERVALO_CONSULTA_MS;  // consulta de inmediato al partir
}

void loop() {
  leerRadio();

  // Fin de un pitido corto de tag
  if (bipActivo && millis() >= finBip) {
    bipActivo = false;
    if (!pitando) sonarBuzzer(false);
  }

  if (estado == REPOSO) {
    if (mensajeTagActivo) {
      if (pantalla.displayAnimate()) {            // terminó de pasar el texto
        mensajeTagActivo = false;
        pantalla.displayClear();
        segundoMostrado = -1;                     // redibuja la hora de inmediato
      }
    } else {
      mostrarHora();
    }
    revisarTag();
    revisarPulsacionLarga();

    if ((long)(millis() - proximaListaTags) >= 0 && WiFi.status() == WL_CONNECTED && !mensajeTagActivo) {
      proximaListaTags = millis() + (actualizarTags() ? INTERVALO_LISTA_MS : REINTENTO_LISTA_MS);
    }

    if (millis() - ultimaConsulta >= INTERVALO_CONSULTA_MS) {
      ultimaConsulta = millis();
      if (WiFi.status() != WL_CONNECTED) {
        Serial.println("Sin Wi-Fi");
        reintentarWifi();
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
        sonarBuzzer(false);
      } else if ((millis() % CICLO_PITIDO_MS) < CICLO_PITIDO_MS / 2) {
        sonarBuzzer(true);
      } else {
        sonarBuzzer(false);
      }
    }
    if (pantalla.displayAnimate()) pantalla.displayReset();  // repite el texto
    if (botonPresionado()) detenerAlarma();
  }
}
