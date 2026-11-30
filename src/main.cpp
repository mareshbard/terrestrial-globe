#include <WiFi.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <Adafruit_MPR121.h>
#include <DFRobotDFPlayerMini.h>

// ==========================================
// Configurações de Rede e ThingsBoard
// ==========================================
const char* WIFI_SSID = "Let Internet";
const char* WIFI_PASS = "leticia1";
const char* TB_HOST = "thingsboard.iracema.xyz"; 
const int TB_PORT = 1885; 
const char* TB_TOKEN = "esp32_globo_terrestre";
const int LED_PIN = 2;

WiFiClient espClient;
PubSubClient mqtt(espClient);

// ==========================================
// Configurações do Áudio (MP3-TF-16P V3.0)
// ==========================================
HardwareSerial dfSerial(2); // UART2 do ESP32: RX=16, TX=17
DFRobotDFPlayerMini myDFPlayer;

const unsigned long COOLDOWN_AUDIO_MS = 1500;
unsigned long ultimoPlayMs = 0;

// ==========================================
// Configuração do MPR121 (Único Módulo)
// ==========================================
Adafruit_MPR121 cap1 = Adafruit_MPR121();
const int numPinos = 9; // Pinos 0 a 8 (Estados do Nordeste)

int mediaCap1[numPinos];
const int threshold = 3;

// ==========================================
// Variáveis do Filtro (Debounce + Histerese)
// ==========================================
const int LIMITE_TOQUE = 4;
const int LIMITE_SOLTA = 5;

int contToqueCap1[numPinos] = {0};
int contSoltaCap1[numPinos] = {0};
bool estadoCap1[numPinos] = {false};

// ==========================================
// Callback MQTT para receber comandos
// ==========================================
void receberComando(char* topic, byte* payload, unsigned int length) {
  String mensagem = "";
  for (unsigned int i = 0; i < length; i++) {
    mensagem += (char)payload[i];
  }
  
  if (mensagem.indexOf("\"params\":true") >= 0) {
    digitalWrite(LED_PIN, HIGH);
    Serial.println("Comando RPC: LED LIGADO");
  } else if (mensagem.indexOf("\"params\":false") >= 0) {
    digitalWrite(LED_PIN, LOW);
    Serial.println("Comando RPC: LED DESLIGADO");
  }
}

// ==========================================
// SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  // 1. Inicializa o MP3-TF-16P V3.0 (RX=16, TX=17)
  dfSerial.begin(9600, SERIAL_8N1, 16, 17);
  delay(1500);

  Serial.println("\nInicializando DFPlayer Mini (V3.0)...");
  myDFPlayer.begin(dfSerial, false, false);
  delay(500);

  myDFPlayer.volume(18);
  delay(500);

  // 2. Conexão Wi-Fi ANTES da calibração do sensor
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("\nA ligar ao Wi-Fi");
  while (WiFi.status() != WL_CONNECTED) { 
    delay(500); 
    Serial.print("."); 
  }
  Serial.println("\nWi-Fi conectado!");
  delay(1000);

  // 3. Inicializa o MPR121 no barramento I2C padrão (Pinos 21/22)
  Wire.begin(21, 22);   
  Serial.println("Inicializando Módulo MPR121 (0x5A)...");
  if (!cap1.begin(0x5A, &Wire)) {
    Serial.println("Módulo MPR121 não encontrado! Verifique os pinos 21 e 22.");
    while (1) { delay(100); }
  }
  
  cap1.writeRegister(0x5C, 0x3F);
  Serial.println("MPR121 inicializado com sucesso!");

  // 4. Calibração das médias base (5 segundos)
  Serial.println("Calculando médias (Não toque no globo!)...");
  long somaCap1[numPinos] = {0};
  int leituras = 0;
  unsigned long tempoInicio = millis();

  while (millis() - tempoInicio < 5000) {
    for (int pino = 0; pino < numPinos; pino++) {
      somaCap1[pino] += cap1.filteredData(pino);
    }
    leituras++;
    delay(10);
  }

  Serial.println("\nMédias Base Obtidas:");
  for (int pino = 0; pino < numPinos; pino++) {
    mediaCap1[pino] = somaCap1[pino] / leituras;
    Serial.printf("Pino %d -> Base: %d\n", pino, mediaCap1[pino]);
  }
  
  // 5. Configuração MQTT
  mqtt.setServer(TB_HOST, TB_PORT);
  mqtt.setCallback(receberComando);
}

// ==========================================
// LOOP
// ==========================================
void loop() {
  if (!mqtt.connected()) {
    if (mqtt.connect("esp32", TB_TOKEN, "")) {
      mqtt.subscribe("v1/devices/me/rpc/request/+");
      Serial.println("Conectado ao ThingsBoard!");
    } else { 
      delay(3000); 
      return; 
    }
  }
  
  mqtt.loop();

  if (myDFPlayer.available()) {
    uint8_t tipo = myDFPlayer.readType();
    int valor = myDFPlayer.read();
    if (tipo == DFPlayerError) {
      Serial.printf("[ERRO DFPlayer] Código: %d\n", valor);
    }
  }
  
  static unsigned long ultimoEnvio = 0;
  if (millis() - ultimoEnvio > 100) {
    String payload = "{";

    for (int pino = 0; pino < numPinos; pino++) {
      int leitura = cap1.filteredData(pino);
      
      bool lendoToque = estadoCap1[pino] 
                        ? (leitura <= (mediaCap1[pino] - threshold)) 
                        : (leitura < (mediaCap1[pino] - threshold));
      
      if (lendoToque) {
        contToqueCap1[pino]++;
        contSoltaCap1[pino] = 0;
      } else {
        contSoltaCap1[pino]++;
        contToqueCap1[pino] = 0;
      }

      if (contToqueCap1[pino] >= LIMITE_TOQUE && !estadoCap1[pino]) {
        estadoCap1[pino] = true;
        int faixa = pino + 1;

        if (millis() - ultimoPlayMs >= COOLDOWN_AUDIO_MS) {
          ultimoPlayMs = millis();
          Serial.printf("[TOQUE] Pino %d | Lida: %d (Base: %d) -> Tocando mp3/%04d.mp3\n", pino, leitura, mediaCap1[pino], faixa);
          myDFPlayer.playMp3Folder(faixa);
        }
      } 
      else if (contSoltaCap1[pino] >= LIMITE_SOLTA && estadoCap1[pino]) {
        estadoCap1[pino] = false;
        Serial.printf("[SOLTOU] Pino %d | Lida: %d (Base: %d)\n", pino, leitura, mediaCap1[pino]);
      }
      
      payload += "\"area" + String(pino + 1) + "\":" + String(estadoCap1[pino] ? "true" : "false");
      if (pino < numPinos - 1) {
        payload += ",";
      }
    }
    
    payload += "}";
    mqtt.publish("v1/devices/me/telemetry", payload.c_str());
    ultimoEnvio = millis();
  }
}