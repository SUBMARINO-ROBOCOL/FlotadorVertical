#include <Arduino.h>

// Configuración de la conexión ESP8266
namespace espCfg {
  const uint32_t baudPC = 115200;    // Velocidad de comunicación con PC (debug)
  const uint32_t baudESP = 115200;   // Velocidad de comunicación con ESP8266

  const char* ssid = "FLOTADOR";      // Nombre del punto de acceso WiFi
  const char* pass = "12345678";      // Contraseña del AP
  const uint16_t tcpPort = 5000;      // Puerto TCP para servidor
}

// Función para leer respuesta del ESP8266 con timeout
String espLeerRespuesta(uint32_t timeoutMs) {
  String rsp = "";  // Respuesta acumulada
  uint32_t t0 = millis();  // Tiempo inicial

  while (millis() - t0 < timeoutMs) {
    while (Serial1.available()) {
      char c = Serial1.read();
      rsp += c;
    }
    if (rsp.indexOf("OK") != -1) return rsp;      // Respuesta exitosa
    if (rsp.indexOf("ERROR") != -1) return rsp;   // Error
    if (rsp.indexOf("FAIL") != -1) return rsp;    // Fallo
  }

  return rsp; // timeout
}

// Función para enviar comando AT al ESP y esperar OK
bool espEnviarYEsperarOK(const String& cmd, uint32_t timeoutMs) {
  while (Serial1.available()) {
    Serial1.read(); // Limpia buffer anterior
  }

  Serial1.print(cmd);
  Serial1.print("\r\n");

  String rsp = espLeerRespuesta(timeoutMs);
  return rsp.indexOf("OK") != -1;  // Retorna true si recibió OK
}

String espRxBuffer = "";           // Buffer para datos RX del ESP
String ultimoMensajeTCP = "";      // Último mensaje TCP recibido
int ultimoLinkID = -1;             // ID del último enlace TCP
uint32_t ultimoChequeoESP = 0;     // Timestamp del último chequeo del ESP
uint8_t fallosESP = 0;             // Contador de fallos del ESP
bool espLista = false;             // Flag si ESP está inicializado

// Función para inicializar el ESP8266
// Función para inicializar el ESP8266
bool espInit() {
  char cmd[100];

  if (!espEnviarYEsperarOK("AT", 1000)) return false;  // Verifica conexión
  espEnviarYEsperarOK("ATE0", 500);  // Desactiva eco

  if (!espEnviarYEsperarOK("AT+CWMODE=2", 1000)) return false;  // Modo AP

  snprintf(cmd, sizeof(cmd), "AT+CWSAP=\"%s\",\"%s\",1,3", espCfg::ssid, espCfg::pass);
  if (!espEnviarYEsperarOK(cmd, 2000)) return false;  // Configura AP

  if (!espEnviarYEsperarOK("AT+CIPMUX=1", 1000)) return false;  // Multiplexación TCP

  // Cierra servidor anterior si existía
  espEnviarYEsperarOK("AT+CIPSERVER=0", 1000);

  snprintf(cmd, sizeof(cmd), "AT+CIPSERVER=1,%u", espCfg::tcpPort);
  if (!espEnviarYEsperarOK(cmd, 2000)) return false;  // Inicia servidor TCP

  return true;
}

}

// Función para leer datos TCP entrantes (+IPD)
bool espLeerIPD(String& payload, int& linkID) {
  while (Serial1.available()) {
    char c = Serial1.read();
    espRxBuffer += c;  // Acumula en buffer
  }

  int ipdStart = espRxBuffer.indexOf("+IPD,");
  if (ipdStart == -1) {
    return false;  // No hay +IPD
  }

  int colonPos = espRxBuffer.indexOf(':', ipdStart);
  if (colonPos == -1) {
    return false; // Cabecera incompleta
  }

  String header = espRxBuffer.substring(ipdStart + 5, colonPos); // ej: "0,4"
  int comaPos = header.indexOf(',');

  if (comaPos == -1) {
    espRxBuffer.remove(0, colonPos + 1); // Descarta basura
    return false;
  }

  String linkStr = header.substring(0, comaPos);
  String lenStr = header.substring(comaPos + 1);

  linkID = linkStr.toInt();
  int dataLen = lenStr.toInt();

  if ((int)espRxBuffer.length() < colonPos + 1 + dataLen) {
    return false; // Payload incompleto
  }

  payload = espRxBuffer.substring(colonPos + 1, colonPos + 1 + dataLen);

  // Borra del buffer la trama procesada
  espRxBuffer.remove(0, colonPos + 1 + dataLen);
  return true;
}

}

// Función para esperar un texto específico en respuesta del ESP
bool espEsperarTexto(const String& texto, uint32_t timeoutMs) {
  String rsp = "";
  uint32_t t0 = millis();

  while (millis() - t0 < timeoutMs) {
    while (Serial1.available()) {
      char c = Serial1.read();
      rsp += c;
    }

    if (rsp.indexOf(texto) != -1) {
      return true;
    }
  }

  return false;
}

// Función para enviar mensaje TCP a un cliente
bool espEnviarTCP(int linkID, const String& msg) {
  while (Serial1.available()) {
    Serial1.read();  // Limpia buffer
  }

  Serial1.print("AT+CIPSEND=");
  Serial1.print(linkID);
  Serial1.print(",");
  Serial1.print(msg.length());
  Serial1.print("\r\n");

  if (!espEsperarTexto(">", 1000)) return false;  // Espera prompt >

  Serial1.print(msg);
  return espEsperarTexto("SEND OK", 2000);  // Confirma envío
}

// Configuración del watchdog para supervisar el ESP
namespace espWatchdog {
  const uint32_t periodoChequeoMs = 2000; // Cada cuánto chequear
  const uint32_t timeoutATMs = 500;       // Timeout para respuesta AT
  const uint8_t maxFallos = 3;            // Máximo fallos consecutivos
}

// Función para construir cadena de estado del sistema
String construirEstado(float profundidadCm, int finCarrera, uint32_t encoderCount) {
  String estado = "PROF_CM=" + String(profundidadCm, 1);
  estado += ";FC=" + String(finCarrera);
  estado += ";ENC=" + String(encoderCount);
  return estado;
}

}

// Modos de operación del sistema
enum class ModoOperacion {
  MANUAL,      // Control manual via TCP
  AUTOMATICO   // Control automático (no implementado)
};

// Estados del sistema
enum class EstadoSistema {
  CALIBRANDO,  // Calibrando posición inicial
  DETENIDO,    // Motor detenido
  SUBIENDO,    // Motor subiendo
  BAJANDO      // Motor bajando
};

ModoOperacion modoActual = ModoOperacion::MANUAL;  // Modo actual
EstadoSistema estadoActual = EstadoSistema::CALIBRANDO;  // Estado actual

// Configuración de pines y variables de sensores
namespace pines {
  const int pinPresion = A10;       // Pin sensor presión
  float offsetPresion = 0.0;        // Offset calibrado
  const int pinCarrera = D9;        // Pin fin de carrera
  const int pinEncoder = D8;        // Pin encoder
  volatile uint32_t contador = 0;   // Contador encoder

  const int PWMA = A0;  // Pines motor
  const int AIN1 = D1;
  const int AIN2 = D2;
  const int STBY = D3;
}

}

// Función de interrupción para contar pulsos del encoder
void contarCambio() {
  pines::contador++;
}

// Función para leer presión con filtro mediano (reduce ruido)
int leerPresionMediana(int pin) {
  const int n = 7;  // Número de lecturas
  int lecturas[7];

  for (int i = 0; i < n; i++) {
    lecturas[i] = analogRead(pin);
    delay(2);  // Pequeño delay entre lecturas
  }

  // Ordenamiento burbuja
  for (int i = 0; i < n - 1; i++) {
    for (int j = i + 1; j < n; j++) {
      if (lecturas[j] < lecturas[i]) {
        int temp = lecturas[i];
        lecturas[i] = lecturas[j];
        lecturas[j] = temp;
      }
    }
  }

  return lecturas[n / 2]; // Valor mediano
}

}

// Estados del motor
void detenerMotor() {
  analogWrite(pines::PWMA, 0);     // PWM a 0
  digitalWrite(pines::AIN2, LOW);
  digitalWrite(pines::AIN1, LOW);
  digitalWrite(pines::STBY, LOW);  // Standby off
}

void subirMotor() {
  analogWrite(pines::PWMA, 255);   // PWM máximo
  digitalWrite(pines::AIN2, LOW);
  digitalWrite(pines::AIN1, HIGH); // Dirección subida
  digitalWrite(pines::STBY, HIGH); // Activar motor
}

void bajarMotor() {
  analogWrite(pines::PWMA, 255);   // PWM máximo
  digitalWrite(pines::AIN2, HIGH);
  digitalWrite(pines::AIN1, LOW);  // Dirección bajada
  digitalWrite(pines::STBY, HIGH); // Activar motor
}

}

void setup() {
  Serial.begin(espCfg::baudPC);     // Serial para debug
  Serial1.begin(espCfg::baudESP);   // Serial para ESP
  delay(2500);  // Espera inicial

  analogReadResolution(12);         // ADC 12 bits (0-4095)
  espLista = espInit();             // Inicializa ESP

  // Configura pines
  pinMode(pines::pinPresion, INPUT);         // Sensor presión
  pinMode(pines::pinCarrera, INPUT_PULLUP);  // Fin de carrera
  pinMode(pines::pinEncoder, INPUT_PULLUP);  // Encoder
  attachInterrupt(digitalPinToInterrupt(pines::pinEncoder), contarCambio, RISING);  // Interrupción encoder

  pinMode(pines::PWMA, OUTPUT);  // Pines motor
  pinMode(pines::AIN2, OUTPUT);
  pinMode(pines::AIN1, OUTPUT);
  pinMode(pines::STBY, OUTPUT);

  detenerMotor(); // Motor en estado seguro

  // Calibración inicial del sensor de presión
  const int numMuestras = 200;
  uint32_t sumaLecturas = 0;

  for (int i = 0; i < numMuestras; i++) {
    sumaLecturas += analogRead(pines::pinPresion);
    delay(5);
  }

  float promedioLectura = sumaLecturas / (float)numMuestras;          // Promedio de lecturas
  float voltajeOffset = promedioLectura * (3.3 / 4095.0) * 1.47;      // Conversión ADC a voltaje 5V
  pines::offsetPresion = (voltajeOffset - 0.5) * 0.3;                 // Conversión voltaje a presión MPa

  if (Serial) {
    Serial.println();
    Serial.println(F("░██████╗ ░█████╗ ███╗ ██╗ ████████╗ █████╗ "));
    Serial.println(F("██╔════╝ ██╔══██╗ ████╗ ██║ ╚══██╔══╝ ██╔══██╗"));
    Serial.println(F("╚█████╗ ███████║ ██╔██╗ ██║ ██║ ███████║"));
    Serial.println(F(" ░╚═══██╗██╔══██║ ██║╚██╗██║ ██║ ██╔══██║"));
    Serial.println(F("██████╔╝ ██║ ██║ ██║ ╚████║ ██║ ██║ ██║"));
    Serial.println(F("╚═════╝ ╚═╝ ╚═╝ ╚═╝ ╚═══╝ ╚═╝ ╚═╝ ╚═╝"));
    Serial.println();
    Serial.println(F(" ▓▒░ ROBOCOL 10/03/2026 ░▒▓"));
    Serial.println();
    Serial.println("");
    Serial.println(" +------------------+");
    Serial.println(" | Sistema iniciado |");
    Serial.println(" +------------------+");
    Serial.println("");
    Serial.println(" Entrando en CALIBRACIÓN");
    Serial.println("");
    Serial.println("Calibración inicial terminada");
    Serial.print("Offset de presion [MPa]: ");
    Serial.println(pines::offsetPresion, 6);
    Serial.println("");
  }

  delay(5000);  // Espera para estabilizar
}

}

int rep = 0;

void loop() {
  // -------------------- Lectura de sensores --------------------

  // Lectura y procesamiento del sensor de presión
  int lecturaPresion = leerPresionMediana(pines::pinPresion);
  float voltajePresion = lecturaPresion * (3.3 / 4095.0) * 1.47;
  float presionMPA = (voltajePresion - 0.5) * 0.3;
  float presionCalibrada = presionMPA - pines::offsetPresion;

  // Cálculo de profundidad en cm usando fórmula física
  float profundidadCm = presionCalibrada * 1000000.0 / (9.81 * 997.0) * 100.0;
  if (profundidadCm < 0.0) {
    profundidadCm = 0;  // Evita valores negativos
  }

  // Lectura de fin de carrera y encoder
  bool finCarrera = digitalRead(pines::pinCarrera);
  uint32_t encoderCount = pines::contador;
  float alturaFlotador = 44.1 - (encoderCount * 10.285714 / 360 * 0.8);  // Cálculo altura

  // -------------------- Recepción TCP --------------------
  String mensaje;
  int linkID;

  if (espLeerIPD(mensaje, linkID)) {  // Si hay mensaje TCP
    String cmd = mensaje;
    cmd.trim();
    cmd.toUpperCase();

    if (Serial) {
      Serial.print("CMD celular = [");
      Serial.print(cmd);
      Serial.println("]");
    }

    if (modoActual == ModoOperacion::MANUAL) {  // Solo en modo manual
      if (cmd == "SUBIR") {
        estadoActual = EstadoSistema::SUBIENDO;
        espEnviarTCP(linkID, "OK_SUBIR");
      } else if (cmd == "BAJAR") {
        estadoActual = EstadoSistema::BAJANDO;
        espEnviarTCP(linkID, "OK_BAJAR");
      } else if (cmd == "STOP") {
        estadoActual = EstadoSistema::DETENIDO;
        espEnviarTCP(linkID, "OK_STOP");
      } else if (cmd == "ESTADO") {
        String respuesta = construirEstado(profundidadCm, finCarrera, encoderCount);
        espEnviarTCP(linkID, respuesta);
      } else {
        espEnviarTCP(linkID, "CMD_INVALIDO");
      }
    }
  }

  // -------------------- Máquina de estados --------------------
  switch (estadoActual) {
    case EstadoSistema::CALIBRANDO:
      if (finCarrera == HIGH) {  // Si llega al fin de carrera
        detenerMotor();
        pines::contador = 0;  // Resetea encoder
        alturaFlotador = 44.1;
        estadoActual = EstadoSistema::DETENIDO;

        if (Serial) {
          Serial.println("Calibración terminada -> DETENIDO");
        }
      } else {
        subirMotor();  // Sigue subiendo hasta fin de carrera
      }
      break;

    case EstadoSistema::DETENIDO:
      detenerMotor();  // Motor apagado
      break;

    case EstadoSistema::SUBIENDO:
      subirMotor();  // Activa motor subida
      break;

    case EstadoSistema::BAJANDO:
      bajarMotor();  // Activa motor bajada
      break;
  }

  // -------------------- Debug periódico --------------------
  if (millis() - rep >= 200) {  // Cada 200ms
    Serial.print(presionCalibrada, 6);
    Serial.print(" | ");
    Serial.print(profundidadCm);
    Serial.print(" | ");
    Serial.print(finCarrera);
    Serial.print(" | ");
    Serial.print(pines::contador);
    Serial.print(" | ");
    Serial.println(alturaFlotador);
    rep = millis();
  }
}