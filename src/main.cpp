#include <Arduino.h>
#include <M5Unified.h>
#include <FastLED.h>
#include <WiFi.h>
#include <esp_bt.h>
#include <esp_wifi.h>


static constexpr int UART_RX_PIN = 2; // G1
static constexpr int UART_TX_PIN = 1; // G2
static constexpr uint32_t UART_BAUD = 115200;
static constexpr size_t LINE_BUF_MAX = 256;

uint32_t lastBtnPress = 0;

uint32_t cycleTime = 1000;
uint32_t lastSendTime = 0;

static constexpr uint16_t TEAM_COLORS[] = {
  0x01,
  0x03,
  0x05,
  0x04,
  0x02,
  0x02
};
static constexpr uint16_t ALLIANCE_COLORS[] = {
  0x01,
  0x03,
  0x01,
  0x03,
  0x01,
  0x03
};
uint16_t ledColor = (TEAM_COLORS[0] <<4) | (ALLIANCE_COLORS[0] & 0x0F);

static constexpr float MAX_HP[] = {
  100.0,
  100.0,
  300.0,
  300.0,
  100.0,
  100.0
};

char lineBuf[LINE_BUF_MAX];
size_t lineLen = 0;

// 送信値（初期 0x64）
float hitPoint = 100;
uint8_t deadState = 0x00;

// ===== 画面縁カラー制御 =====
static constexpr int BORDER_W = 6; // 縁の太さ（好みで調整）
static constexpr uint16_t BORDER_COLORS[] = {
  TFT_RED,
  TFT_BLUE,
  TFT_MAGENTA,
  TFT_CYAN,
  TFT_GREEN,
  TFT_GREEN
};

static constexpr size_t BORDER_COLORS_N = sizeof(BORDER_COLORS) / sizeof(BORDER_COLORS[0]);
size_t borderIdx = 0;

// ===== LEDカラー制御 =====
static constexpr int LED_PIN = 35;   // AtomS3LiteのRGB LEDピン（違ったらここだけ変える）
static constexpr int LED_NUM = 1;
CRGB leds[LED_NUM];

void initOnboardLed() {
  FastLED.addLeds<WS2812, LED_PIN, GRB>(leds, LED_NUM);
  FastLED.setBrightness(64); // 0-255
  leds[0] = CRGB::Black;
  FastLED.show();
}

void setOnboardLedFromBorder() {
  uint16_t c = BORDER_COLORS[borderIdx];

  // 16bit(R5G6B5) -> 8bit RGB
  uint8_t r = ((c >> 11) & 0x1F) * 255 / 31;
  uint8_t g = ((c >>  5) & 0x3F) * 255 / 63;
  uint8_t b = ((c >>  0) & 0x1F) * 255 / 31;

  leds[0].setRGB(r/2, g/2, b/2);
  FastLED.show();
}

void drawBorder(uint16_t col) {
  auto& d = M5.Display;
  int w = d.width();
  int h = d.height();

  // 画面全体を一旦黒でクリアしてもよいが，縁だけ更新する
  d.fillRect(0, 0, w, BORDER_W, col);                 // 上
  d.fillRect(0, h - BORDER_W, w, BORDER_W, col);     // 下
  d.fillRect(0, 0, BORDER_W, h, col);                // 左
  d.fillRect(w - BORDER_W, 0, BORDER_W, h, col);     // 右
}

void drawHP() {
  auto& d = M5.Display;

  // 内側領域だけ消す（縁は残す）
  d.fillRect(BORDER_W, BORDER_W,
             d.width() - 2 * BORDER_W,
             d.height() - 2 * BORDER_W,
             TFT_BLACK);

  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.setTextSize(2);

  // 表示文字（例: "HP: 90"）
  char s[32];
  // 小数を出したくないなら整数で表示
  if(BORDER_COLORS[borderIdx]!=TFT_GREEN){
    sprintf(s, "HP:%d", (int)lroundf(hitPoint));
  }else{
    sprintf(s, "Barrier");
  }
  

  // 中央配置
  int16_t x = (d.width() - d.textWidth(s)) / 2;
  int16_t y = (d.height() - d.fontHeight()) / 2;
  d.setCursor(x, y);
  d.print(s);
}

void sendResponse() {
  char txBuf[64];

  uint8_t hpHex = (uint8_t)(hitPoint / MAX_HP[borderIdx] * 100);

  if (hitPoint == 0.0) {
    ledColor = (0x06 << 4) | (ALLIANCE_COLORS[borderIdx] & 0x0F);
    deadState = 0x03;
  } else {
    deadState = 0x01;
  }

  sprintf(txBuf,
          "AA,00,%02X,%02X,%02X,01\n",
          deadState,
          ledColor,
          hpHex);

  // 1文字ずつ送信
  for (size_t i = 0; txBuf[i] != '\0'; ++i) {
    Serial1.write(txBuf[i]);
    delay(1);              // 1ms待つ

    if (txBuf[i] == '\n') {
      delay(10);           // 改行後に10ms待つ
    }
  }
}

void handleLine() {
  if (lineLen == 0) return;

  lineBuf[lineLen] = '\0';
  //Serial.print("RX: ");
  //Serial.println(lineBuf);

  // BBから始まるコマンドなら 0x10 ずつ減算（0未満にしない）
  if (strncmp(lineBuf, "BB", 2) == 0 && BORDER_COLORS[borderIdx]!=TFT_GREEN) {
      if (hitPoint >= 10.0) {
        hitPoint -= 10.0;
      }else{
        hitPoint = 0.0;
      }
      drawHP();
  }
  lineLen = 0;
}

bool waitForCCAndShowInit() {
  auto& d = M5.Display;

  // 表示
  d.setTextSize(2);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.setCursor(BORDER_W + 4, BORDER_W + 4);
  d.print("Initialize...");

  // 受信バッファ初期化
  lineLen = 0;

  // CCが来るまで待つ
  while (true) {
    M5.update();

    while (Serial1.available() > 0) {
      char c = (char)Serial1.read();
      if (c == '\r') continue;

      if (c == '\n') {
        // 1行確定
        lineBuf[lineLen] = '\0';
        //Serial.print("RX(init): ");
        //Serial.println(lineBuf);

        // "CC" で始まるか判定
        if (strncmp(lineBuf, "CC", 2) == 0) {
          // 表示をクリアして開始
          d.fillRect(BORDER_W + 0, BORDER_W + 0,
                     d.width() - 2 * BORDER_W,
                     d.height() - 2 * BORDER_W,
                     TFT_BLACK);
          d.setCursor(BORDER_W + 4, BORDER_W + 4);
          d.print("start");
          delay(200);
          // start表示も消すならここでクリア
          d.fillRect(BORDER_W + 0, BORDER_W + 0,
                     d.width() - 2 * BORDER_W,
                     d.height() - 2 * BORDER_W,
                     TFT_BLACK);
          lineLen = 0;
          return true;
        }

        // 違う行なら捨てて継続
        lineLen = 0;
      } else {
        if (lineLen < LINE_BUF_MAX - 1) {
          lineBuf[lineLen++] = c;
        } else {
          lineLen = 0; // 溢れたら破棄
        }
      }
    }

    delay(1);
  }
}


void setup() {
  // ---- WiFi OFF ----
  WiFi.mode(WIFI_OFF);
  esp_wifi_stop();

  // ---- Bluetooth OFF ----
  btStop();
  esp_bt_controller_disable();

  //Serial.begin(115200);
  unsigned long t0 = millis();
  //while (!Serial && millis() - t0 < 2000) delay(10);

  auto cfg = M5.config();
  M5.begin(cfg);
  initOnboardLed();
  M5.Display.clear(TFT_BLACK);

  Serial1.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);

  //Serial.println("UART logger start");
  leds[0].setRGB(128, 128, 128);
  FastLED.show();
  waitForCCAndShowInit();
  lastSendTime=millis();
  drawBorder(BORDER_COLORS[borderIdx]);
  setOnboardLedFromBorder();
  drawHP();
  
}


void loop() {
  // ボタン更新
  M5.update();

  // BtnAで縁色切り替え
  if (M5.BtnA.wasPressed()) {
    if(millis()-lastBtnPress>=200) {
      borderIdx = (borderIdx + 1) % BORDER_COLORS_N;
      drawBorder(BORDER_COLORS[borderIdx]);
      setOnboardLedFromBorder();
      hitPoint = MAX_HP[borderIdx];
      ledColor=(TEAM_COLORS[borderIdx] <<4) | (ALLIANCE_COLORS[borderIdx] & 0x0F);
      drawHP();
      lastBtnPress=millis();
    }
  }

  if(millis()-lastSendTime>=cycleTime){
    sendResponse();
    lastSendTime=millis();
  }
  // UART受信
  while (Serial1.available() > 0) {
    char c = (char)Serial1.read();

    if (c == '\n') {
      handleLine();
      continue;
    }

    if (lineLen < LINE_BUF_MAX - 1) {
      lineBuf[lineLen++] = c;
    } else {
      lineLen = 0; // 溢れたら破棄
    }
  }

  delay(1);
}
