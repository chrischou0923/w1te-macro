/*==================================================================================
  控制科實作試題 (ESP32 改寫版)

  硬體：ESP32 + 1602 I2C LCD + SG90 伺服馬達 + 外接按鈕開關

  動作要求：
    1. 開機 / Reset 後回復初始狀態：停止、角度 0 度、方向順時針 (C.W.)。
    2. 按鈕「短按」：切換 運轉 / 停止 一次，不改變位置與方向。
    3. 按鈕「長按」(≥1 秒)：改變旋轉方向一次，不改變位置與運轉/停止狀態。
    4. 運轉時每 0.3 秒移動 5 度，在 0 ~ 180 度之間做順時針/逆時針往復循環。
       (0°→5°→…→180°→175°→…→5°→0°)
    5. 1602 LCD 即時(平滑不停頓)顯示：
         Status: Stop / Running
         Angle : 0 ~ 180
         方向  : C.W. (順時針) / C.C.W. (逆時針)

  方向定義 (依參考接線圖)：
    角度遞增(0→180) = 順時針 C.W.
    角度遞減(180→0) = 逆時針 C.C.W.
  ==================================================================================*/

#include <LiquidCrystal_I2C.h>      // 引用 LiquidCrystal_I2C 函式庫
#include <ESP32Servo.h>             // 引用 ESP32Servo 函式庫

//-----------------------------------------------------------------------------------
// 接腳設定 (可自行決定 I/O 接腳)
//-----------------------------------------------------------------------------------
const int SERVO_PIN  = 15;          // 伺服馬達信號接腳
const int BUTTON_PIN = 4;           // 按鈕開關接腳 (使用內部 Pull-up，按下接 GND 為 LOW)

//-----------------------------------------------------------------------------------
// 物件建立
//-----------------------------------------------------------------------------------
LiquidCrystal_I2C lcd(0x27, 16, 2); // 建立 LiquidCrystal_I2C 物件 (I2C 位址 0x27，16x2)
Servo MyServo;                      // 建立 SERVO 物件

//-----------------------------------------------------------------------------------
// 受控狀態變數
//-----------------------------------------------------------------------------------
int  angle      = 0;                // 目前定位角度 (0~180)，初始 0 度
int  step       = 5;                // 每次移動量：+5 = 順時針(C.W.)、-5 = 逆時針(C.C.W.)
bool running    = false;            // 運轉狀態：false = 停止、true = 運轉，初始停止

const int  ANGLE_MIN  = 0;          // 最小角度
const int  ANGLE_MAX  = 180;        // 最大角度
const int  ANGLE_STEP = 5;          // 每次移動度數
const unsigned long MOVE_INTERVAL = 300;  // 移動間隔 0.3 秒 (毫秒)

//-----------------------------------------------------------------------------------
// 計時 / 按鈕變數 (非阻塞式處理)
//-----------------------------------------------------------------------------------
unsigned long lastMoveTime  = 0;    // 上一次移動的時間戳記

const unsigned long LONG_PRESS_MS = 1000;  // 長按判定門檻 1 秒
const unsigned long DEBOUNCE_MS   = 30;    // 去彈跳時間

int  lastBtnReading  = HIGH;        // 上一次讀到的按鈕電位 (未按 = HIGH)
int  btnState        = HIGH;        // 去彈跳後的穩定狀態
unsigned long lastDebounceTime = 0; // 最近一次電位變化時間
unsigned long pressStartTime   = 0; // 按下開始的時間戳記
bool longFired       = false;       // 此次按壓是否已觸發長按

//-----------------------------------------------------------------------------------
// LCD 顯示快取 (僅在數值變動時更新，避免閃爍)
//-----------------------------------------------------------------------------------
bool lastRunning = !false;          // 強制第一次更新
int  lastAngle   = -1;
int  lastStep    = 0;

//===================================================================================
void setup() {
  Serial.begin(9600);                       // 啟動串列埠 (除錯用)

  pinMode(BUTTON_PIN, INPUT_PULLUP);        // 按鈕使用內部 Pull-up

  MyServo.attach(SERVO_PIN, 500, 2400);     // 初始化伺服馬達，SG90：500us~2400us
  MyServo.write(angle);                     // 移動到初始定位角度 (0 度)

  lcd.init();                               // 初始化 LCD
  lcd.backlight();                          // 開啟背光
  lcd.clear();

  updateLCD();                              // 顯示初始狀態
}

//===================================================================================
void loop() {
  handleButton();     // 處理按鈕 (短按 / 長按)
  handleServo();      // 處理伺服馬達往復運轉
  updateLCD();        // 即時更新 LCD 顯示
}

//===================================================================================
// 按鈕處理：短按 -> 切換運轉/停止；長按(≥1秒) -> 改變旋轉方向
//===================================================================================
void handleButton() {
  int reading = digitalRead(BUTTON_PIN);

  // 偵測電位變化，重置去彈跳計時
  if (reading != lastBtnReading) {
    lastDebounceTime = millis();
  }
  lastBtnReading = reading;

  // 電位穩定超過去彈跳時間才視為有效狀態
  if (millis() - lastDebounceTime > DEBOUNCE_MS) {
    if (reading != btnState) {
      btnState = reading;

      if (btnState == LOW) {
        // 按下 -> 記錄起始時間
        pressStartTime = millis();
        longFired = false;
      } else {
        // 放開 -> 若尚未觸發長按，則視為短按
        if (!longFired) {
          running = !running;             // 短按：切換運轉/停止
        }
      }
    }
  }

  // 按住期間，達到長按門檻即觸發 (一次按壓只觸發一次)
  if (btnState == LOW && !longFired &&
      (millis() - pressStartTime >= LONG_PRESS_MS)) {
    step = -step;                         // 長按：反轉旋轉方向
    longFired = true;
  }
}

//===================================================================================
// 伺服馬達處理：運轉時每 0.3 秒移動 5 度，於 0~180 度間往復循環
//===================================================================================
void handleServo() {
  if (!running) {
    return;                               // 停止狀態不移動
  }

  if (millis() - lastMoveTime >= MOVE_INTERVAL) {
    lastMoveTime = millis();

    angle += step;                        // 依目前方向移動

    // 到達邊界 -> 反彈，方向(C.W./C.C.W.)隨之改變
    if (angle >= ANGLE_MAX) {
      angle = ANGLE_MAX;
      step  = -ANGLE_STEP;                // 改為逆時針 (遞減)
    } else if (angle <= ANGLE_MIN) {
      angle = ANGLE_MIN;
      step  = ANGLE_STEP;                 // 改為順時針 (遞增)
    }

    MyServo.write(angle);                 // 移動到定位角度
  }
}

//===================================================================================
// LCD 更新：僅在數值變動時改寫，達到平滑不停頓的效果
//===================================================================================
void updateLCD() {
  // 第一列：Status
  if (running != lastRunning) {
    lcd.setCursor(0, 0);
    lcd.print("Status: ");
    if (running) {
      lcd.print("Running");
    } else {
      lcd.print("Stop.  ");               // 後方補空白蓋掉殘字
    }
    lastRunning = running;
  }

  // 第二列：Angle 與方向
  if (angle != lastAngle || step != lastStep) {
    lcd.setCursor(0, 1);
    lcd.print("Angle:");

    // 角度靠左固定寬度 3 (補空白避免殘字)
    lcd.setCursor(6, 1);
    lcd.print("   ");
    lcd.setCursor(6, 1);
    lcd.print(angle);

    // 方向顯示於固定欄位 (第 10 欄起)
    lcd.setCursor(10, 1);
    if (step > 0) {
      lcd.print("C.W.  ");                // 順時針
    } else {
      lcd.print("C.C.W.");                // 逆時針
    }

    lastAngle = angle;
    lastStep  = step;
  }
}
