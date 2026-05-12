#include <Arduino.h>

// Conexión de la ESP8266
      namespace espCfg{
        const uint32_t baudPC = 115200;
        const uint32_t baudESP = 115200;

        const char* ssid = "FLOTADOR";
        const char* pass = "12345678";
        const uint16_t tcpPort = 5000;
      }
      String espLeerRespuesta(uint32_t timeoutMs){
        String rsp = "";
        uint32_t t0 = millis();

        while (millis()-t0 < timeoutMs){
          while ( Serial1.available()){
            char c = Serial1.read();
            rsp += c;
          }
          if (rsp.indexOf("OK") != -1)  return rsp;
          if (rsp.indexOf("ERROR") != -1) return rsp;
          if (rsp.indexOf("FAIL") != -1) return rsp;
        }

        return rsp; //timeout
      }
      bool espEnviarYEsperarOK(const String& cmd, uint32_t timeoutMs){
        while (Serial1.available()){
          Serial1.read(); // Limpia basura anterior
        }

        Serial1.print(cmd);
        Serial1.print("\r\n");

        String rsp = espLeerRespuesta(timeoutMs);
        return rsp.indexOf("OK") != -1;
      }
      String espRxBuffer = "";
      String ultimoMensajeTCP = "";
      int ultimoLinkID = -1;
      uint32_t ultimoChequeoESP = 0;
      uint8_t fallosESP = 0;
      bool espLista = false;
      bool espInit() {
        char cmd[100];

        if (!espEnviarYEsperarOK("AT", 1000)) return false;

        espEnviarYEsperarOK("ATE0", 500);

        if (!espEnviarYEsperarOK("AT+CWMODE=2", 1000)) return false;

        snprintf(cmd, sizeof(cmd),
                "AT+CWSAP=\"%s\",\"%s\",1,3",
                espCfg::ssid, espCfg::pass);
        if (!espEnviarYEsperarOK(cmd, 2000)) return false;

        if (!espEnviarYEsperarOK("AT+CIPMUX=1", 1000)) return false;

        // Cierra servidor anterior si existía
        espEnviarYEsperarOK("AT+CIPSERVER=0", 1000);

        snprintf(cmd, sizeof(cmd),
                "AT+CIPSERVER=1,%u",
                espCfg::tcpPort);
        if (!espEnviarYEsperarOK(cmd, 2000)) return false;

        return true;
      }
      bool espLeerIPD(String& payload, int& linkID) {
        while (Serial1.available()) {
          char c = Serial1.read();
          espRxBuffer += c;
        }

        int ipdStart = espRxBuffer.indexOf("+IPD,");
        if (ipdStart == -1) {
          return false;
        }

        int colonPos = espRxBuffer.indexOf(':', ipdStart);
        if (colonPos == -1) {
          return false;  // todavía no llegó toda la cabecera
        }

        String header = espRxBuffer.substring(ipdStart + 5, colonPos);  // ejemplo: "0,4"
        int comaPos = header.indexOf(',');
        if (comaPos == -1) {
          espRxBuffer.remove(0, colonPos + 1);  // descarta basura mal formada
          return false;
        }

        String linkStr = header.substring(0, comaPos);
        String lenStr  = header.substring(comaPos + 1);

        linkID = linkStr.toInt();
        int dataLen = lenStr.toInt();

        if ((int)espRxBuffer.length() < colonPos + 1 + dataLen) {
          return false;  // todavía no llegó todo el payload
        }

        payload = espRxBuffer.substring(colonPos + 1, colonPos + 1 + dataLen);

        // borra del buffer la trama ya procesada
        espRxBuffer.remove(0, colonPos + 1 + dataLen);
        return true;
      }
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
      bool espEnviarTCP(int linkID, const String& msg) {
        while (Serial1.available()) {
          Serial1.read();
        }

        Serial1.print("AT+CIPSEND=");
        Serial1.print(linkID);
        Serial1.print(",");
        Serial1.print(msg.length());
        Serial1.print("\r\n");

        if (!espEsperarTexto(">", 1000)) return false;

        Serial1.print(msg);

        return espEsperarTexto("SEND OK", 2000);
      }
      // Supervisión de la ESP
      namespace espWatchdog {
  const uint32_t periodoChequeoMs = 2000;   // cada cuánto probar AT
  const uint32_t timeoutATMs = 500;         // cuánto esperar respuesta
  const uint8_t maxFallos = 3;              // cuántos fallos seguidos tolerar
}

      String construirEstado(float profundidadCm, int finCarrera, uint32_t encoderCount) {
        String estado = "PROF_CM=" + String(profundidadCm, 1);
        estado += ";FC=" + String(finCarrera);
        estado += ";ENC=" + String(encoderCount);
        return estado;
      }


// Modo y Estado
enum class ModoOperacion { MANUAL, 
                           AUTOMATICO};
enum class EstadoSistema { CALIBRANDO,
                           DETENIDO,
                           SUBIENDO,
                           BAJANDO };
ModoOperacion modoActual = ModoOperacion::MANUAL;
EstadoSistema estadoActual = EstadoSistema::CALIBRANDO;

// Pines conectados
namespace pines{
  const int pinPresion = A10;           // Sensor presión
    float offsetPresion = 0.0;          // Valor de referencia en superficie
  const int pinCarrera = D9;            // Fin de carrera
  const int pinEncoder = D8;            // Encoder
    volatile uint32_t contador = 0;     // Contador estados del encoder
  const int PWMA = A0;
  const int AIN1 = D1;
  const int AIN2 = D2;
  const int STBY = D3;
}
// Contador del encoder
void contarCambio(){
  pines::contador++;
}

int leerPresionMediana(int pin){
  const int n = 7;
  int lecturas[7];

  for(int i = 0; i < n; i++){
    lecturas[i] = analogRead(pin);
    delay(2);
  }

  // Ordenamiento simple
  for(int i = 0; i < n - 1; i++){
    for(int j = i + 1; j < n; j++){
      if(lecturas[j] < lecturas[i]){
        int temp = lecturas[i];
        lecturas[i] = lecturas[j];
        lecturas[j] = temp;
      }
    }
  }
  return lecturas[n / 2];   // valor central
}


// Estados del motor
void detenerMotor() {
  analogWrite(pines::PWMA, 0);
  digitalWrite(pines::AIN2, LOW);
  digitalWrite(pines::AIN1, LOW);
  digitalWrite(pines::STBY, LOW);
}
void subirMotor() {
  analogWrite(pines::PWMA, 255);
  digitalWrite(pines::AIN2, LOW);
  digitalWrite(pines::AIN1, HIGH);
  digitalWrite(pines::STBY, HIGH);
}
void bajarMotor() {
  analogWrite(pines::PWMA, 255);
  digitalWrite(pines::AIN2, HIGH);
  digitalWrite(pines::AIN1, LOW);
  digitalWrite(pines::STBY, HIGH);
}
uint32_t rep = 0;
uint32_t encoderPrev = 0;
float alturaFlotador = 0;
float alturaObjetivoCm = 44.1;
const float pasoPorPulsoCm = 0.8 / 35.0;
const float alturaMaxCm = 43.8;
const float alturaMinCm = 38.8;
const float toleranciaAlturaCm = 0.1;

void setup(){
  Serial.begin(espCfg::baudPC);    // solo debug
  Serial1.begin(espCfg::baudESP);  // Xiao <-> ESP-01
  delay(2500);
  analogReadResolution(12);  // 12 bits -> 0-4095

  espLista = espInit();

  ultimoChequeoESP = millis();
  fallosESP = 0;
  espRxBuffer = "";


  // Lectura de pines
  pinMode(pines::pinPresion, INPUT);          // Presión
  pinMode(pines::pinCarrera, INPUT_PULLUP);   // Fin de Carrera
  pinMode(pines::pinEncoder, INPUT_PULLUP);   // Encoder
    attachInterrupt(digitalPinToInterrupt(pines::pinEncoder), contarCambio, RISING);
  pinMode(pines::PWMA, OUTPUT);               // Pines motor
  pinMode(pines::AIN2, OUTPUT);               //      |
  pinMode(pines::AIN1, OUTPUT);               //      |
  pinMode(pines::STBY, OUTPUT);               //      |
  detenerMotor();                             // Motor en estado seguro


  // Primera lectura del sensor de presión
  const int numMuestras = 200;
  uint32_t sumaLecturas = 0;
  for(int i = 0; i < numMuestras; i++){
    sumaLecturas += analogRead(pines::pinPresion);
    delay(5);
  }
  float promedioLectura = sumaLecturas / (float)numMuestras;      // Promedio de lecturas
  float voltajeOffset = promedioLectura * (3.3 / 4095.0) * 1.47;  // Conversión de lecturas a voltaje de 5V
  pines::offsetPresion  = (voltajeOffset - 0.5) *0.3;                    // Conversión de voltaje a Presión en MPA


  if (Serial) {
    Serial.println();
    Serial.println(F("░██████╗ ░█████╗  ███╗   ██╗ ████████╗  █████╗ "));
    Serial.println(F("██╔════╝ ██╔══██╗ ████╗  ██║ ╚══██╔══╝ ██╔══██╗"));
    Serial.println(F("╚█████╗  ███████║ ██╔██╗ ██║    ██║    ███████║"));
    Serial.println(F(" ░╚═══██╗██╔══██║ ██║╚██╗██║    ██║    ██╔══██║"));
    Serial.println(F("██████╔╝ ██║  ██║ ██║ ╚████║    ██║    ██║  ██║"));
    Serial.println(F("╚═════╝  ╚═╝  ╚═╝ ╚═╝  ╚═══╝    ╚═╝    ╚═╝  ╚═╝"));
    Serial.println();
    Serial.println(F("          ▓▒░  ROBOCOL 10/03/2026 ░▒▓"));
    Serial.println();
    Serial.println("");
    Serial.println("             +------------------+");
    Serial.println("             | Sistema iniciado |");
    Serial.println("             +------------------+");
    Serial.println("");
    Serial.println("            Entrando en CALIBRACIÓN");
    Serial.println("");
    Serial.println("Calibración inicial terminada");
    Serial.print("Offset de presion [MPa]: ");
    Serial.println(pines::offsetPresion, 6);
    Serial.println("");
  }
  delay(5000);
}


void loop() {
  // -------------------- Lectura de sensores --------------------
  int lecturaPresion = leerPresionMediana(pines::pinPresion);
  float voltajePresion = lecturaPresion * (3.3 / 4095.0) * 1.47;
  float presionMPA = (voltajePresion - 0.5) * 0.3;
  float presionCalibrada = presionMPA - pines::offsetPresion;

  float profundidadCm = presionCalibrada * 1000000.0 / (9.81 * 997.0) * 100.0;
  if (profundidadCm < 0.0) profundidadCm = 0.0;

  bool finCarrera = digitalRead(pines::pinCarrera);

  uint32_t encoderCount = pines::contador;
  uint32_t deltaPulsos = encoderCount - encoderPrev;
  encoderPrev = encoderCount;

  // -------------------- Recepción TCP --------------------
  String mensaje;
  int linkID;

  if (espLeerIPD(mensaje, linkID)) {
    String cmd = mensaje;
    cmd.trim();
    cmd.toUpperCase();

    if (Serial) {
      Serial.print("CMD celular = [");
      Serial.print(cmd);
      Serial.println("]");
    }

    if (modoActual == ModoOperacion::MANUAL) {
      if (cmd == "SUBIR") {
        estadoActual = EstadoSistema::SUBIENDO;
        espEnviarTCP(linkID, "OK_SUBIR");
      }
      else if (cmd == "BAJAR") {
        estadoActual = EstadoSistema::BAJANDO;
        espEnviarTCP(linkID, "OK_BAJAR");
      }
      else if (cmd == "STOP") {
        estadoActual = EstadoSistema::DETENIDO;
        espEnviarTCP(linkID, "OK_STOP");
      }
      else if (cmd == "ESTADO") {
        String respuesta = construirEstado(profundidadCm, finCarrera, encoderCount);
        espEnviarTCP(linkID, respuesta);
      }
      else if (cmd.startsWith("IR=")) {
        String valorStr = cmd.substring(3);
        float nuevaAltura = valorStr.toFloat();

        if (nuevaAltura >= alturaMinCm && nuevaAltura <= alturaMaxCm) {
          alturaObjetivoCm = nuevaAltura;
          modoActual = ModoOperacion::AUTOMATICO;
          espEnviarTCP(linkID, "OK_IR");
        } else {
          espEnviarTCP(linkID, "ALTURA_FUERA_DE_RANGO");
        }
      }
      else {
        espEnviarTCP(linkID, "CMD_INVALIDO");
      }
    }
  }

  // -------------------- Máquina de estados --------------------
  if (modoActual == ModoOperacion::AUTOMATICO) {
    float errorAltura = alturaObjetivoCm - alturaFlotador;

    if (errorAltura > toleranciaAlturaCm) {
      estadoActual = EstadoSistema::SUBIENDO;
    }
    else if (errorAltura < -toleranciaAlturaCm) {
      estadoActual = EstadoSistema::BAJANDO;
    }
    else {
      estadoActual = EstadoSistema::DETENIDO;
      modoActual = ModoOperacion::MANUAL;

      if (Serial) {
        Serial.println("Objetivo alcanzado -> MANUAL");
      }
    }
  }

  switch (estadoActual) {
    case EstadoSistema::CALIBRANDO:
      if (finCarrera == HIGH) {
        detenerMotor();
        pines::contador = 0;
        encoderPrev = 0;
        alturaFlotador = alturaMinCm;
        estadoActual = EstadoSistema::DETENIDO;

        if (Serial) {
          Serial.println("Calibración terminada -> DETENIDO");
        }
      } else {
        bajarMotor();
      }
      break;

    case EstadoSistema::DETENIDO:
      detenerMotor();
      break;

    case EstadoSistema::SUBIENDO:
      if (alturaFlotador >= alturaMaxCm) {
        detenerMotor();
        alturaFlotador = alturaMaxCm;
        estadoActual = EstadoSistema::DETENIDO;
      } else {
        subirMotor();
        alturaFlotador += (deltaPulsos/1.9) * pasoPorPulsoCm;
        if (alturaFlotador > alturaMaxCm) {
          alturaFlotador = alturaMaxCm;
        }
      }
      break;

    case EstadoSistema::BAJANDO:
      if (finCarrera == HIGH) {
        detenerMotor();
        alturaFlotador = alturaMinCm;
        estadoActual = EstadoSistema::DETENIDO;
      } else {
        bajarMotor();
        alturaFlotador -= (deltaPulsos/1.9) * pasoPorPulsoCm;
        if (alturaFlotador < alturaMinCm) {
          alturaFlotador = alturaMinCm;
        }
      }
      break;
  }

  // -------------------- Supervisión / recuperación de la ESP --------------------
  if (millis() - ultimoChequeoESP >= espWatchdog::periodoChequeoMs) {
    ultimoChequeoESP = millis();

    // No revisar AT si hay tráfico TCP pendiente
    if (espRxBuffer.length() == 0 && !Serial1.available()) {
      bool okAT = espEnviarYEsperarOK("AT", espWatchdog::timeoutATMs);

      if (okAT) {
        fallosESP = 0;
        espLista = true;
      } else {
        fallosESP++;
        espLista = false;

        if (Serial) {
          Serial.print("Fallo ESP #");
          Serial.println(fallosESP);
        }

        if (fallosESP >= espWatchdog::maxFallos) {
          detenerMotor();

          if (Serial) {
            Serial.println("Intentando recuperar ESP...");
          }

          // Dar tiempo a que la ESP termine de arrancar si volvió de una caída
          delay(2500);

          while (Serial1.available()) {
            Serial1.read();
          }

          espRxBuffer = "";
          ultimoLinkID = -1;

          espLista = espInit();

          if (espLista) {
            fallosESP = 0;

            if (Serial) {
              Serial.println("ESP recuperada");
            }
          } else {
            fallosESP = 0;   // reinicia el ciclo para volver a intentar limpio

            if (Serial) {
              Serial.println("No se pudo recuperar la ESP");
            }
          }
        }
      }
    }
  }

  if (millis() - rep >= 100) {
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