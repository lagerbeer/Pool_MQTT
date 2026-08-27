#include <Arduino.h>
#include <PxMatrix.h>
#include <Adafruit_GFX.h> // Add this line
#include <ESP8266WiFi.h>
#include <PubSubClient.h>

// WiFi settings
const char* ssid = "your-wifi-ssid";
const char* password = "your-wifi-password";

// MQTT settings
const char* mqtt_server = "192.168.1.100"; // e.g., "192.168.1.100"
const int mqtt_port = 1883;
const char* mqtt_user = "your-mqtt-user"; // Optional, leave empty if not used
const char* mqtt_password = "your-mqtt-password"; // Optional, leave empty if not used
const char* mqtt_client_id = "pool_temps";
const char* mqtt_topic = "pool_temps/feeds";

// Pin definitions for P3 64x32 RGB LED Matrix
#define P_LAT 16  // D0
#define P_A   5   // D1
#define P_B   4   // D2
#define P_C   15  // D8
#define P_D   12  // D6
#define P_E   0   // D3
#define P_OE  2   // D4

// PxMatrix display configuration
PxMatrix display(64, 32, P_LAT, P_OE, P_A, P_B, P_C, P_D);

// WiFi and MQTT clients
WiFiClient espClient;
PubSubClient client(espClient);

// Buffer for MQTT message
char message[50];

void setup_wifi() {
  delay(10);
  Serial.println("Connecting to WiFi...");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("");
  Serial.println("WiFi connected");
  Serial.println("IP address: ");
  Serial.println(WiFi.localIP());
}

void callback(char* topic, byte* payload, unsigned int length) {
  Serial.print("Message arrived [");
  Serial.print(topic);
  Serial.print("] ");
  // Clear message buffer
  memset(message, 0, sizeof(message));
  // Copy payload to message buffer
  for (unsigned int i = 0; i < length && i < sizeof(message) - 1; i++) {
    message[i] = (char)payload[i];
  }
  Serial.println(message);
  // Display the message on the LED matrix
  display.clearDisplay();
  display.setTextColor(display.color565(255, 0, 0)); // Red text
  display.setCursor(2, 12); // Adjust cursor for visibility
  display.print(message);
  display.display(70); // Update display
}

void reconnect() {
  while (!client.connected()) {
    Serial.print("Attempting MQTT connection...");
    if (client.connect(mqtt_client_id, mqtt_user, mqtt_password)) {
      Serial.println("connected");
      client.subscribe(mqtt_topic);
    } else {
      Serial.print("failed, rc=");
      Serial.print(client.state());
      Serial.println(" try again in 5 seconds");
      delay(5000);
    }
  }
}

void setup() {
  Serial.begin(115200);
  // Initialize display
  display.begin(16); // 1/16 scan rate for 64x32 matrix
  display.setFastUpdate(true);
  display.clearDisplay();
  display.setTextWrap(false);
  display.setBrightness(50); // Adjust brightness (0-255)

  // Connect to WiFi
  setup_wifi();

  // Setup MQTT
  client.setServer(mqtt_server, mqtt_port);
  client.setCallback(callback);
}

void loop() {
  if (!client.connected()) {
    reconnect();
  }
  client.loop();
  // Keep display updated
  display.display(70);
}