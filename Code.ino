// Wifi and server, make sure to edit the ""
static constexpr const char* WIFI_SSID = "YOUR_WIFI_NAME";
static constexpr const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";
static constexpr const char* SERVER = "https://xxxx-xx-xx-xx.ngrok-free.app"; // Your ngrok base URL (no trailing slash)
static constexpr const char* API_SEND_PATH = "/api/send";
static constexpr const char* CHAT_NAME = "";
static constexpr const char* HTTP_USERNAME = "";
static constexpr const char* HTTP_PASSWORD = "";

// Secret API Key for authentication with proxy
static constexpr const char* API_KEY = "sk-calc_secret_key_88321";

// Credentials go here if you set up a proxy
#define USE_PROXY
static constexpr const char* PROXY_USER = "";
static constexpr const char* PROXY_PASS = "";

#define SECURE

#include "./launcher.h"
#include <TICL.h>
#include <CBL2.h>
#include <TIVar.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiClient.h>
#include <HTTPClient.h>
#include <UrlEncode.h>
#include <Preferences.h>
#include <base64.h>

#ifdef CAMERA
#include <esp_camera.h>
#define CAMERA_MODEL_XIAO_ESP32S3
#include "./camera_pins.h"
#include "./camera_index.h"
#endif

constexpr auto TIP = D1;
constexpr auto RING = D10;
constexpr auto MAXHDRLEN = 16;
constexpr auto MAXDATALEN = 4096;
constexpr auto MAXARGS = 5;
constexpr auto MAXSTRARGLEN = 256;
constexpr auto PICSIZE = 756;
constexpr auto PICVARSIZE = PICSIZE + 2;

CBL2 cbl(TIP, RING);

struct Header {
  uint8_t m_machine_id;
  uint8_t m_cmd_id;
  uint16_t m_data_len;
} __attribute__((packed));

enum Commands {
  REQ = 0x01,
  RTS = 0x06,
  ACK = 0x56,
  ERR = 0x5a,
  RDY = 0x68,
  SCR = 0x6d,
  DATA = 0x15,
  EOT = 0x92,
  CTS = 0x09
};

enum Errors {
  OK = 0,
  ERR_TIMEOUT = 1,
  ERR_READ = 2,
  ERR_WRITE = 3,
  ERR_CHKSUM = 4,
  ERR_HEADER = 5,
  ERR_VARHEADER = 6,
  ERR_ABORT = 7
};

unsigned char picture_header[] = {
  0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

unsigned char string_header[] = {
  0x02, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

unsigned char appvar_header[] = {
  0x02, 0x00, 0x00, 0x00, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

unsigned char msg_header[4] = { 0x08, 0x00, 0x00, 0x00 };

size_t splitString(const String& input, char delimiter, String tokens[], size_t maxTokens) {
  size_t tokenCount = 0;
  int start = 0;
  int end = input.indexOf(delimiter);

  while (end != -1 && tokenCount < maxTokens) {
    tokens[tokenCount++] = input.substring(start, end);
    start = end + 1;
    end = input.indexOf(delimiter, start);
  }

  if (tokenCount < maxTokens) {
    tokens[tokenCount++] = input.substring(start);
  }

  return tokenCount;
}

uint16_t dataLength;

String parseJSONString(const String& json, const String& key) {
  int keyIndex = json.indexOf("\"" + key + "\":");
  if (keyIndex == -1) return "";

  int valueStart = json.indexOf("\"", keyIndex + key.length() + 3);
  if (valueStart == -1) return "";

  int valueEnd = json.indexOf("\"", valueStart + 1);
  if (valueEnd == -1) return "";

  return json.substring(valueStart + 1, valueEnd);
}

int sendVar(unsigned char header[11], uint8_t program[], int variableSize) {
  header[1] = variableSize & 0xff;
  header[2] = (variableSize >> 8) & 0xff;

  msg_header[1] = RTS;
  msg_header[2] = 0x0b;
  msg_header[3] = 0x00;

  auto rtsVal = cbl.send(msg_header, header, 11);
  if (rtsVal) {
    Serial.print("rts return: ");
    Serial.println(rtsVal);
    return rtsVal;
  }

  cbl.resetLines();
  auto ackVal = cbl.get(msg_header, NULL, &dataLength, 0);
  if (ackVal || msg_header[1] != ACK) {
    Serial.print("ack return: ");
    Serial.println(ackVal);
    return ackVal;
  }

  auto ctsRet = cbl.get(msg_header, NULL, &dataLength, 0);
  if (ctsRet || msg_header[1] != CTS) {
    Serial.print("cts return: ");
    Serial.println(ctsRet);
    return ctsRet;
  }

  msg_header[1] = ACK;
  msg_header[2] = 0x00;
  msg_header[3] = 0x00;
  ackVal = cbl.send(msg_header, NULL, 0);
  if (ackVal || msg_header[1] != ACK) {
    Serial.print("ack cts return: ");
    Serial.println(ackVal);
    return ackVal;
  }

  msg_header[1] = DATA;
  msg_header[2] = variableSize & 0xff;
  msg_header[3] = (variableSize >> 8) & 0xff;
  auto dataRet = cbl.send(msg_header, program, variableSize);
  if (dataRet) {
    Serial.print("data return: ");
    Serial.println(dataRet);
    return dataRet;
  }

  ackVal = cbl.get(msg_header, NULL, &dataLength, 0);
  if (ackVal || msg_header[1] != ACK) {
    Serial.print("ack data: ");
    Serial.println(ackVal);
    return ackVal;
  }

  msg_header[1] = EOT;
  msg_header[2] = 0x00;
  msg_header[3] = 0x00;
  auto eotVal = cbl.send(msg_header, NULL, 0);
  if (eotVal) {
    Serial.print("eot return: ");
    Serial.println(eotVal);
    return eotVal;
  }

  return 0;
}

int sendAppVar(const char* name, uint8_t appvar[], int appvarSize) {
  memcpy(&appvar_header[3], name, 8);
  return sendVar(appvar_header, appvar, appvarSize);
}

int sendPic(int pic_number, uint8_t pic[]) {
  picture_header[3] = 0x07;
  picture_header[4] = pic_number;

  uint8_t picture_variable[PICVARSIZE];
  picture_variable[0] = PICSIZE & 0xff;
  picture_variable[1] = (PICSIZE >> 8) & 0xff;
  memcpy(&picture_variable[2], pic, PICSIZE);

  return sendVar(picture_header, picture_variable, PICVARSIZE);
}

int sendString(int string_number, const char* str) {
  string_header[3] = string_number;
  int stringLength = strlen(str);
  int variableSize = stringLength + 2;

  uint8_t* string_variable = (uint8_t*)malloc(variableSize);
  string_variable[0] = stringLength & 0xff;
  string_variable[1] = (stringLength >> 8) & 0xff;
  memcpy(&string_variable[2], str, stringLength);

  int errVal = sendVar(string_header, string_variable, variableSize);
  free(string_variable);

  return errVal;
}

String makePostRequest(const String& path, const String& text, bool includeChatName) {
  if (WiFi.status() != WL_CONNECTED) {
    return "Error: WiFi disconnected";
  }

#ifdef SECURE
  WiFiClientSecure client;
  client.setInsecure();
#else
  WiFiClient client;
#endif

  HTTPClient http;
  String fullUrl = String(SERVER) + path;

  http.begin(client, fullUrl);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-API-Key", API_KEY); // Send secret API Key header
  http.addHeader("ngrok-skip-browser-warning", "true"); // Bypasses ngrok free-tier landing page

  if (strlen(HTTP_USERNAME) > 0 && strlen(HTTP_PASSWORD) > 0) {
    http.setAuthorization(HTTP_USERNAME, HTTP_PASSWORD);
  }

#ifdef USE_PROXY
  if (strlen(PROXY_USER) > 0 && strlen(PROXY_PASS) > 0) {
    String auth = String(PROXY_USER) + ":" + String(PROXY_PASS);
    String authEncoded = base64::encode(auth);
    http.addHeader("Proxy-Authorization", "Basic " + authEncoded);
  }
#endif

  String requestBody = "{\"text\":\"" + text + "\"";

  if (includeChatName && strlen(CHAT_NAME) > 0) {
    requestBody += ",\"chat_name\":\"" + String(CHAT_NAME) + "\"";
  }

  requestBody += "}";

  int httpResponseCode = http.POST(requestBody);
  String response = "";

  if (httpResponseCode > 0) {
    response = http.getString();
  } else {
    response = "HTTP Error: " + String(httpResponseCode);
  }

  http.end();
  return response;
}

void setup() {
  Serial.begin(115200);

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected.");
}

void loop() {
  cbl.resetLines();

  msg_header[0] = 0x08;
  msg_header[1] = 0x00;
  msg_header[2] = 0x00;
  msg_header[3] = 0x00;

  uint8_t buffer[MAXDATALEN];

  int getRet = cbl.get(msg_header, buffer, &dataLength, 0);

  if (getRet == 0) {
    if (msg_header[1] == RTS) {
      msg_header[1] = ACK;
      msg_header[2] = 0x00;
      msg_header[3] = 0x00;

      cbl.send(msg_header, NULL, 0);

      msg_header[1] = CTS;
      msg_header[2] = 0x00;
      msg_header[3] = 0x00;

      cbl.send(msg_header, NULL, 0);

      cbl.resetLines();

      cbl.get(msg_header, NULL, &dataLength, 0);

      cbl.get(msg_header, buffer, &dataLength, 0);

      msg_header[1] = ACK;
      msg_header[2] = 0x00;
      msg_header[3] = 0x00;

      cbl.send(msg_header, NULL, 0);

      cbl.get(msg_header, NULL, &dataLength, 0);

      msg_header[1] = ACK;
      msg_header[2] = 0x00;
      msg_header[3] = 0x00;

      cbl.send(msg_header, NULL, 0);

      int varLen = buffer[0] | (buffer[1] << 8);

      String commandStr = "";
      for (int i = 2; i < varLen + 2; i++) {
        commandStr += (char)buffer[i];
      }

      Serial.print("Received Command: ");
      Serial.println(commandStr);

      String tokens[MAXARGS];
      size_t count = splitString(commandStr, ' ', tokens, MAXARGS);

      if (count > 0) {
        String mainCmd = tokens[0];

        if (mainCmd == "SEND") {
          String fullText = "";
          for (size_t i = 1; i < count; i++) {
            fullText += tokens[i];
            if (i < count - 1) fullText += " ";
          }

          String response = makePostRequest(API_SEND_PATH, fullText, true);
          String parsedResponse = parseJSONString(response, "response");

          if (parsedResponse.length() == 0) {
            parsedResponse = response;
          }

          sendString(1, parsedResponse.c_str());
        } 
        else if (mainCmd == "LAUNCH") {
          sendAppVar("LAUNCH", __launcher_var, sizeof(__launcher_var));
        }
      }
    }
  }

  delay(20);
}
