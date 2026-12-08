#include <LiquidCrystal_PCF8574.h>
#include <Adafruit_AHTX0.h>
#include <Ticker.h>
#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include <Wire.h>
#include "MCP23017.h"
#include <ArduinoJson.h>
#include <EEPROM.h>
#include "config.h"   // 本地 WiFi 凭据，不入库；模板见 config.h.example

// EEPROM存储配置
#define EEPROM_SIZE 1024        // 分配EEPROM大小（字节）
#define SSID_ADDR 0             // SSID存储起始地址
#define PASS_ADDR 64            // 密码存储起始地址（假设最大64字节）
#define MAGIC_NUM 0xAA          // 校验字节，用于判断是否已保存有效配置
#define FLOW_ADDR 128           // 流量值存储起始地址（4字节）

Ticker OnesecondTicker;
Ticker OneMillsecondTicker;

LiquidCrystal_PCF8574 lcd(0x27);
Adafruit_AHTX0 aht;
MCP23017 mcp;

sensors_event_t m_humidity, m_temperature;  //温湿度传感器
int Flag_Onescond = 0;

#define TdsSensorPin  A0    // TDS传感器引脚
#define FLOW_SENSOR_PIN 14
#define FLOW_FACTOR   450.0

#define DEBOUNCE_TIME 20    // 消抖时间 (ms)
#define BUTTON1_PIN   12    // GPIO12 按键1
#define BUTTON2_PIN   13    // GPIO13 按键2
#define BUTTON3_PIN   10    // GPIO10 按键3

#define MOTOR1_PIN    0     // EX_GPIOA0
#define VALVE1_PIN    1     // EX_GPIOA1
#define MOTOR2_PIN    2     // EX_GPIOA2
#define VALVE2_PIN    3     // EX_GPIOA3
#define UV_PIN        4     // EX_GPIOA4

volatile unsigned long pulseCount = 0;
unsigned long count = 0;
float flowRate = 0.0; // 流速 单位 ml/每分钟
float Total_flow = 0.0; // 总流量 单位L
float Current_flow = 0.0; // 当前流量 单位ml

int adcRawValue = 0;
float voltage = 0.0;
float tdsValue = 0.0;

// WiFi 任务状态枚举
enum WiFiConnState {
  WIFI_IDLE,
  WIFI_CONNECTING,
  WIFI_CONNECTED,
  WIFI_DISCONNECTED,
  WIFI_FAIL
};

// const char* ssid = "ls-2017";
// const char* password = "ls64053031";
String ssid = WIFI_SSID;
String password = WIFI_PASSWORD;
const char* mqtt_server = "broker-cn.emqx.io"; // broker-cn.emqx.io www.mqtt-dashboard.com
const char* topic_pub = "dongda/esp8266/data";
const char* topic_sub = "dongda/esp8266/cmd";

class WiFiTask {
private:
  WiFiConnState  state;
  unsigned long lastAttemptTime;
  const unsigned long connectTimeout = 10000;   // 连接超时 10秒
  const unsigned long retryInterval = 30000;     // 失败后 30秒 重试
  int failCount;
  const int maxRetries = 3;                       // 最大重试次数

public:
  WiFiTask() : state(WIFI_IDLE), lastAttemptTime(0), failCount(0) {}

  // 初始化（只需设置模式，不阻塞）
  void begin() {
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    delay(100);
    state = WIFI_IDLE;
  }

  // 在 loop 中周期性调用（建议每次 loop 调用一次）
  void update() {
    unsigned long now = millis();

    switch (state) {
      case WIFI_IDLE:
        if (EEPROM.read(EEPROM_SIZE - 1) != MAGIC_NUM) {          
          ;// 无配置信息
        }else{
          // 读取SSID
          ssid = "";
          for (int i = SSID_ADDR; i < PASS_ADDR; i++) {
            char c = EEPROM.read(i);
            if (c == '\0') break;
            ssid += c;
          }

          // 读取密码
          password = "";
          for (int i = PASS_ADDR; i < EEPROM_SIZE - 1; i++) {
            char c = EEPROM.read(i);
            if (c == '\0') break;
            password += c;
          }

          // 开始连接
          Serial.println("开始连接 WiFi...");
          WiFi.mode(WIFI_STA);
          WiFi.begin(ssid, password);
          Serial.print("ssid: ");
          Serial.print(ssid);
          Serial.print(" password: ");
          Serial.print(password);
          Serial.println(WiFi.localIP());
          lastAttemptTime = now;
          state = WIFI_CONNECTING;
        }
        break;

      case WIFI_CONNECTING:
        if (WiFi.status() == WL_CONNECTED) {
          Serial.println("WiFi 连接成功！");
          Serial.print("IP 地址: ");
          Serial.println(WiFi.localIP());
          failCount = 0;
          state = WIFI_CONNECTED;
        } else if (now - lastAttemptTime > connectTimeout) {
          // 连接超时
          Serial.println("连接超时");
          WiFi.disconnect();
          failCount++;
          if (failCount >= maxRetries) {
            state = WIFI_FAIL;
          } else {
            // 稍后重试
            lastAttemptTime = now;
            state = WIFI_IDLE;  // 重新进入空闲，下一循环重试
          }
        }
        break;

      case WIFI_CONNECTED:
        if (WiFi.status() != WL_CONNECTED) {
          Serial.println("WiFi 连接丢失！");
          state = WIFI_DISCONNECTED;
        }
        break;

      case WIFI_DISCONNECTED:
        // 尝试重连
        Serial.println("尝试重连...");
        WiFi.reconnect();
        lastAttemptTime = now;
        state = WIFI_CONNECTING;
        break;

      case WIFI_FAIL:
        // 连接失败，等待一段时间后再试
        if (now - lastAttemptTime > retryInterval) {
          failCount = 0;
          state = WIFI_IDLE;
        }
        break;
    }
  }

  // 查询是否已连接
  bool isConnected() {
    return state == WIFI_CONNECTED;
  }

  // 获取当前状态（可用于 LCD 显示）
  WiFiConnState getState() {
    return state;
  }

  // 获取状态文本（用于显示）
  String getStateString() {
    switch (state) {
      case WIFI_IDLE:         return "Idle";
      case WIFI_CONNECTING:   return "Connecting...";
      case WIFI_CONNECTED:    return "Connected";
      case WIFI_DISCONNECTED: return "Disconnected";
      case WIFI_FAIL:         return "Failed";
      default:                return "Unknown";
    }
  }

  // 手动开始连接
  void start() {
    state = WIFI_IDLE;
  }
};

WiFiTask wifiTask;
WiFiClient espClient;
PubSubClient client(espClient);

unsigned long lastMsg = 0;
#define MSG_BUFFER_SIZE	(50)
char msg[MSG_BUFFER_SIZE];
int value = 0;

// 每个按键的去抖数据结构
struct Button {
  int pin;                // 引脚号
  int count;              // 连续采样计数器（用于去抖）
  int stableState;        // 当前稳定状态（LOW=按下，HIGH=释放）
  int lastRawState;       // 上一次原始采样值（辅助去抖）
  bool pressed;           // 短按事件标志（在主循环中处理）
};

const int buttonPins[] = {BUTTON1_PIN, BUTTON2_PIN, BUTTON3_PIN};
const int numButtons = 3;
Button buttons[numButtons];

// 状态枚举
enum State {
  STATE_IDLE,          // 空闲（停止）
  STATE_PUMP,          // 抽水
  STATE_WATER_DRAIN,   // 排水
  STATE_AIR_RELEASE    // 排空气
};

State currentState = STATE_IDLE;  // 开始状态
unsigned long stateStartTime = 0; // 记录状态开始时间
int currentProcess = 0;// 当前运行的流程：0=无，1=主流程（抽水→排水→排空气），2=强制排水（排水→排空气）
// 各状态持续时间常量（毫秒）
const unsigned long PUMP_DURATION = 5 * 60 * 1000;      // 5分钟
const unsigned long WATER_DRAIN_DURATION = 2 * 60 * 1000; // 2分钟
const unsigned long AIR_RELEASE_DURATION = 10 * 1000;    // 10秒
unsigned long elapsed = 0;  // 当前流程占用时间


void OnesecondTimer(){
  Flag_Onescond = 1;
  noInterrupts();
  count = pulseCount;
  flowRate = count * 60  * 1500 / 4100 ;
  if(currentState == STATE_PUMP){ // 抽水 状态才记录
    Total_flow = Total_flow + flowRate/60;
    Current_flow = Current_flow + flowRate/60;
    EEPROM.put(FLOW_ADDR, Total_flow);
    // EEPROM.commit();
  }
  
  pulseCount = 0;
  interrupts();
}

void IRAM_ATTR pulseCounter() {
  pulseCount++;
}

// 自定义WIFI信号图样
byte signal_5[8] = {  0B00000,  0B00000,  0B01111,  0B00111,  0B00011,  0B00001,  0B00001,  0B00001 };
byte signal_4[8] = {  0B00000,  0B00000,  0B01111,  0B00111,  0B00011,  0B00001,  0B00001,  0B00001 };
byte signal_3[8] = {  0B00000,  0B00000,  0B00000,  0B00111,  0B00011,  0B00001,  0B00001,  0B00001 };
byte signal_2[8] = {  0B00000,  0B00000,  0B00000,  0B00000,  0B00011,  0B00001,  0B00001,  0B00001 };
byte signal_1[8] = {  0B00000,  0B00000,  0B00000,  0B00000,  0B00000,  0B00001,  0B00001,  0B00001 };
byte signal_0[8] = {  0B10001,  0B01011,  0B00101,  0B01011,  0B10001,  0B00001,  0B00001,  0B00001 };

void setup_wifi() {
  delay(10);
  // We start by connecting to a WiFi network
  Serial.println();
  Serial.print("Connecting to ");
  Serial.println(ssid);

  // 自定义信号字符
  lcd.createChar(0, signal_0);
  lcd.createChar(1, signal_1);
  lcd.createChar(2, signal_2);
  lcd.createChar(3, signal_3);
  lcd.createChar(4, signal_4);
  lcd.createChar(5, signal_5);

  wifiTask.begin();
  // WiFi.mode(WIFI_STA);
  // WiFi.begin(ssid, password);

  // while (WiFi.status() != WL_CONNECTED) {
  //   delay(500);
  //   Serial.print(".");
  //   lcd.createChar(0, signal_0);
  //   lcd.setCursor(0, 0);
  //   lcd.write(0);
  // }

  // randomSeed(micros());

  // Serial.println("");
  // Serial.println("WiFi connected");
  // Serial.println("IP address: ");
  // Serial.println(WiFi.localIP());
}

void callback(char* topic, byte* payload, unsigned int length) {
  // 1. 将接收到的字节流转换为字符串
  String message;
  for (int i = 0; i < length; i++) {
    message += (char)payload[i];
  }

  // 2. 可选：只处理我们订阅的命令主题的消息
  if (String(topic) == topic_sub) {
    Serial.println("收到命令: " + message);
    // 3. 解析JSON命令（这里需要 ArduinoJson 库）
    DynamicJsonDocument doc(1024);
    deserializeJson(doc, message);

    // // 4. 根据命令内容执行动作
    if (doc.containsKey("cmd")){    
      String State = doc["cmd"];
      if (State == "01") {
        mcp.digitalWrite(0, HIGH);
      }else if(State == "00"){
        mcp.digitalWrite(0, LOW);;
      }else if(State == "11") {
        mcp.digitalWrite(1, HIGH);
      }else if(State == "10"){
        mcp.digitalWrite(1, LOW);;
      }else if(State == "21") {
        mcp.digitalWrite(2, HIGH);
      }else if(State == "20"){
        mcp.digitalWrite(2, LOW);
      }else if(State == "31") {
        mcp.digitalWrite(3, HIGH);
      }else if(State == "30"){
        mcp.digitalWrite(3, LOW);;
      }else if(State == "41") {
        mcp.digitalWrite(4, HIGH);
      }else if(State == "40"){
        mcp.digitalWrite(4, LOW);;
      }else if(State == "51") {
        mcp.digitalWrite(5, HIGH);
      }else if(State == "50"){
        mcp.digitalWrite(5, LOW);;
      }else if(State == "pump"){
        Current_flow = 0;
        startMainProcess();
        Serial.println("mqqt pump start");
      }else if(State == "wash"){
        startForceDrain();
        Serial.println("mqqt wash start");
      }else if(State == "stop"){
        stopState();
        changeState(STATE_IDLE);
        Serial.println("mqqt stop");
      }else if(State == "clear"){
        Total_flow = 0;
        EEPROM.put(FLOW_ADDR, Total_flow);
        EEPROM.commit();
      }
      else{
        Serial.println("Error command");
        Serial.println(State);
      }
    }
  }
}

void reconnect() {
  // Loop until we're reconnected
  // while (!client.connected()) {
    Serial.print("Attempting MQTT connection...");
    // Create a random client ID
    String clientId = "ESP8266Client-";
    clientId += String(random(0xffff), HEX);
    // Attempt to connect
    if (client.connect(clientId.c_str())) {
      Serial.println("connected");
      // Once connected, publish an announcement...
      client.publish(topic_pub, "hello world");
      // ... and resubscribe
      client.subscribe("inTopic");

      client.subscribe(topic_sub); // 订阅命令主题
      Serial.println("已订阅命令主题: " + String(topic_sub));
    } else {
      Serial.print("failed, rc=");
      Serial.print(client.state());
      // Serial.println(" try again in 5 seconds");
      // Wait 5 seconds before retrying
      // delay(5000);
    }
  // }
}

void publishSensorData() {
  // ... 读取传感器数据 ...
  String msg = "{\"temp\":" + String(m_temperature.temperature) + ",\"hum\":" + String(m_humidity.relative_humidity) + ",\"tds\":" + String(tdsValue) + ",\"flowRate\":" + String(flowRate) + ",\"Total\":" + String(Total_flow) + ",\"Current\":" + String(Current_flow) +"}";
  // 发布到指定主题
  client.publish(topic_pub, msg.c_str());
}

// 显示帮助信息
void showHelp() {
  Serial.println(F("\n commend lists:"));
  Serial.println(F("  ssid xxxxxx          - set wifi ssid"));
  Serial.println(F("  password xxxxx       - set wifi password"));
  Serial.println(F("  save wifi            - save wifi config to EEPROM"));
  Serial.println(F("  clear                - clear total flow"));
  Serial.println(F("  pump                 - start pump"));
  Serial.println(F("  wash                 - start wash"));
  Serial.println(F("  stop                 - stop pump"));
  Serial.println();
}


void IRAM_ATTR scanKeys() {
  for (int i = 0; i < numButtons; i++) {
    int reading = digitalRead(buttons[i].pin);  // 读取当前电平
    
    // 如果当前读数与上一次采样不同，重置计数器
    if (reading != buttons[i].lastRawState) {
      buttons[i].count = 0;
      buttons[i].lastRawState = reading;
    } 
    else {
      // 相同则增加计数，但不超过一个阈值（防止溢出）
      if (buttons[i].count < 10) {   // 阈值可调，10ms 连续相同则视为稳定
        buttons[i].count++;
      }
    }
    
    // 当连续采样次数达到阈值（10ms 稳定）且与当前稳定状态不同时，更新稳定状态
    if (buttons[i].count == 10) {
      if (reading != buttons[i].stableState) {
        buttons[i].stableState = reading;
        
        // 检测到按下（低电平）
        if (reading == LOW) {
          buttons[i].pressed = true;   // 设置短按标志（将在主循环中处理）
        }
        // 若需要检测释放事件，可在此添加 released 标志
      }
    }
  }
}

// 停止状态函数
void stopState() {
  mcp.digitalWrite(MOTOR1_PIN, LOW);   // 电机1关闭
  mcp.digitalWrite(VALVE1_PIN, LOW);   // 电磁阀1关闭
  mcp.digitalWrite(MOTOR2_PIN, LOW);   // 电机2关闭
  mcp.digitalWrite(VALVE2_PIN, LOW);   // 电磁阀2关闭
  mcp.digitalWrite(UV_PIN, LOW);       // 关闭UV灯
  EEPROM.commit();                     // 保存数据
}

// 反冲洗放水状态函数
void backwashWaterState() {
  mcp.digitalWrite(MOTOR1_PIN, LOW);   // 电机1关闭
  mcp.digitalWrite(VALVE1_PIN, HIGH);  // 电磁阀1开启
  mcp.digitalWrite(MOTOR2_PIN, HIGH);  // 电机2开启
  mcp.digitalWrite(VALVE2_PIN, HIGH);  // 电磁阀2开启
}

// 反冲洗放空气状态函数
void backwashAirState() {
  mcp.digitalWrite(MOTOR1_PIN, LOW);   // 电机1关闭
  mcp.digitalWrite(VALVE1_PIN, HIGH);  // 电磁阀1开启
  mcp.digitalWrite(MOTOR2_PIN, HIGH);  // 电机2开启
  mcp.digitalWrite(VALVE2_PIN, LOW);   // 电磁阀2关闭
}

// 抽水状态函数
void pumpState() {
  mcp.digitalWrite(UV_PIN, HIGH);       // 开启UV灯
  mcp.digitalWrite(MOTOR1_PIN, HIGH);  // 电机1开启
  mcp.digitalWrite(VALVE1_PIN, LOW);   // 电磁阀1关闭
  mcp.digitalWrite(MOTOR2_PIN, HIGH);  // 电机2开启
  mcp.digitalWrite(VALVE2_PIN, LOW);   // 电磁阀2关闭
}

// 切换状态并调用对应的动作函数
void changeState(State newState) {
  currentState = newState;
  stateStartTime = millis();

  switch (newState) {
    case STATE_IDLE:
      stopState();
      break;
    case STATE_PUMP:
      pumpState();
      break;
    case STATE_WATER_DRAIN:
      backwashWaterState();
      break;
    case STATE_AIR_RELEASE:
      backwashAirState();
      break;
  }
}

// 启动强制排水（排水→排空气）
void startForceDrain() {
  if (currentState == STATE_IDLE) {
    currentProcess = 2;
    stopState();
    changeState(STATE_WATER_DRAIN);
    Serial.println("Force drain started: WATER DRAIN for 2min");
  }
}

// 启动主流程（抽水→排水→排空气）
void startMainProcess() {
  if (currentState == STATE_IDLE) {
    currentProcess = 1;
    stopState();          // 确保停止
    changeState(STATE_PUMP);
    Serial.println("Main process started: PUMP for 5min");
  }
}

void processCommand(String cmd) {
  cmd.trim();  // 去除首尾空格
  if (cmd.length() == 0) return;

  // 分割命令和参数
  int spaceIndex = cmd.indexOf(' ');
  String command = (spaceIndex == -1) ? cmd : cmd.substring(0, spaceIndex);
  String param = (spaceIndex == -1) ? "" : cmd.substring(spaceIndex + 1);
  command.toLowerCase();

  if(command == "help") {
    showHelp();
  }else if(command == "set01") {
    mcp.digitalWrite(0, HIGH);
  }else if(command == "set00") {
    mcp.digitalWrite(0, LOW);
  }else if(command == "set11") {
    mcp.digitalWrite(1, HIGH);
  }else if(command == "set10") {
    mcp.digitalWrite(1, LOW);
  }else if(command == "set21") {
    mcp.digitalWrite(2, HIGH);
  }else if(command == "set20"){
    mcp.digitalWrite(2, LOW);
  }else if(command == "set31") {
    mcp.digitalWrite(3, HIGH);
  }else if(command == "set30"){
    mcp.digitalWrite(3, LOW);
  }else if(command == "set41") {
    mcp.digitalWrite(4, HIGH);
  }else if(command == "set40"){
    mcp.digitalWrite(4, LOW);
  }else if(command == "set51") {
    mcp.digitalWrite(5, HIGH);
  }else if(command == "set50"){
    mcp.digitalWrite(5, LOW);
  }else if(command == "pump"){
    Current_flow = 0;
    startMainProcess();
    Serial.println("comm pump start");
  }else if(command == "wash"){
    startForceDrain();
    Serial.println("comm wash start");
  }else if(command == "stop"){
    stopState();
    changeState(STATE_IDLE);
    Serial.println("comm stop");
  }else if(command == "clear"){
    Total_flow = 0;
    EEPROM.put(FLOW_ADDR, Total_flow);
    EEPROM.commit();
  }
  else if(command == "ssid"){
    ssid = param;    
    Serial.print("ssid:");
    Serial.println(param);
  }else if(command == "password"){
    password = param;    
    Serial.print("password:");
    Serial.println(param);
  }else if(command == "save"){
    if(param = "wifi"){
      // 写入SSID
      for (unsigned int i = 0; i < ssid.length(); i++) {
        EEPROM.write(SSID_ADDR + i, ssid[i]);
      }
      EEPROM.write(SSID_ADDR + ssid.length(), '\0'); // 字符串结束符
      // 写入密码
      for (unsigned int i = 0; i < password.length(); i++) {
        EEPROM.write(PASS_ADDR + i, password[i]);
      }
      EEPROM.write(PASS_ADDR + password.length(), '\0');
      // 写入校验字节
      EEPROM.write(EEPROM_SIZE - 1, MAGIC_NUM);
      EEPROM.commit();

      Serial.print("wifi: ssid: ");
      Serial.print(ssid);
      Serial.print(" password: ");
      Serial.println(password);
    }    
  }else if(command == "reset"){
    ESP.reset();
  }
  else {
    Serial.print(F("未知命令: "));
    Serial.println(cmd);
    showHelp();
  }
}

void setup() {
  Serial.begin(115200);
  Serial.print("System starting...");
  EEPROM.begin(EEPROM_SIZE);  // 读取设置
  
  EEPROM.get(FLOW_ADDR, Total_flow); // // 读取之前保存的流量值

  lcd.begin(20, 4); // 通过I2C向地址0x27发送初始化指令
  lcd.setBacklight(127);  // 设置LCD背光灯亮度
  lcd.clear();  // 清屏

  aht.begin();  // 通过I2C向地址0x38发送初始化指令

  Wire.begin(); // NodeMCU作为主设备启动I2C总线

  OnesecondTicker.attach(1.0, OnesecondTimer); // 参数1：时间间隔（秒） 参数2：回调函数
  pinMode(FLOW_SENSOR_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(FLOW_SENSOR_PIN), pulseCounter, RISING);

  mcp.begin(6); // 通讯地址设置为 6  A2,A1,A1分别为 110 = 6
  for(int i=0; i<6; i++)
  {
    mcp.pinMode(i, OUTPUT); // 初始化A0 - A6 为输出
  }

  setup_wifi();
  client.setServer(mqtt_server, 1883);
  client.setCallback(callback);

  pinMode(TdsSensorPin,INPUT);

  // 初始化每个按键
  for (int i = 0; i < numButtons; i++) {
    pinMode(buttonPins[i], INPUT_PULLUP);   // 启用内部上拉
    buttons[i].pin = buttonPins[i];
    buttons[i].count = 0;
    buttons[i].stableState = HIGH;          // 初始状态为高（释放）
    buttons[i].lastRawState = HIGH;         // 假设刚上电时未按下
    buttons[i].pressed = false;
  }
  
  OneMillsecondTicker.attach_ms(1, scanKeys); // 启动 Ticker 定时器，每 1ms 调用一次 scanKeys

  stopState();
  currentState = STATE_IDLE;
  stateStartTime = millis();
}

void loop() {

  client.loop();
  wifiTask.update();

  // 处理短按事件
  for (int i = 0; i < numButtons; i++) {
    if (buttons[i].pressed) {
      buttons[i].pressed = false;  // 清除标志

      Serial.print("Button on GPIO");
      Serial.print(buttons[i].pin);
      Serial.println(" short pressed");
      
      // 按键处理程序
      if (currentState == STATE_IDLE) {        
        switch(buttons[i].pin){
          case BUTTON1_PIN: // BUTTON1被按下
            Current_flow = 0;
            startMainProcess();
            Serial.println("key pump start");
            break;

          case BUTTON2_PIN: // BUTTON2被按下
            startForceDrain();
            Serial.println("key wash start");
            break;

          default:
            break;
        }
      }else{
        if(elapsed > (10 * 1000)){ // 10秒内又被按到，就忽略按键，防止电机反复开关
          stopState();
          changeState(STATE_IDLE);
          Serial.println("key stop");
        }
      }
    }
  }

  if (Flag_Onescond == 1){
    Flag_Onescond = 0;

    adcRawValue = analogRead(TdsSensorPin);
    voltage = (adcRawValue / 4096.0) * 3.300 * 1.15;
    float compensationCoefficient = 1.0 + 0.02 * (25.0 - 25.0); // 取消温度补偿
    float compensationVolatge = voltage / compensationCoefficient;
    tdsValue = (133.42 * compensationVolatge * compensationVolatge * compensationVolatge - 255.86 * compensationVolatge * compensationVolatge + 857.39 * compensationVolatge) * 0.5;

    
    aht.getEvent(&m_humidity, &m_temperature); // 获取温湿度数据
    lcd.setCursor(0, 1);
    lcd.print(Total_flow / 1000);
    lcd.print(" ");    
    lcd.print(Current_flow / 1000);
    lcd.print("     ");
    lcd.setCursor(0, 0);
    lcd.print((unsigned long)flowRate);
    lcd.print(" ");
    lcd.print(elapsed / 1000);
    lcd.print("     ");

    lcd.setCursor(0, 2);
    lcd.print(m_temperature.temperature);
    lcd.print(" C ");
    lcd.print(m_humidity.relative_humidity);
    lcd.print("% rH   ");
    lcd.setCursor(0, 3);
    lcd.print(tdsValue);
    lcd.print(" ppm   ");
 
    Serial.print("Total_flow: ");
    Serial.print(Total_flow);
    Serial.print(" | Current_flow: ");
    Serial.print(Current_flow);
    Serial.print(" | Temperature: ");
    Serial.print(m_temperature.temperature);
    Serial.print(" ℃");
    Serial.print(" | Humidity: ");
    Serial.print(m_humidity.relative_humidity);
    Serial.print(" %");
    Serial.print(" | TDS: ");
    Serial.print(tdsValue);
    Serial.print(" ppm");
    Serial.print(" | flowRate: ");
    Serial.print(flowRate);
    Serial.println(" ml/s");

    Serial.print(wifiTask.getStateString());
    if (wifiTask.isConnected()) {
      int rssi = WiFi.RSSI();
      Serial.print(" : ");
      Serial.print(rssi);
      Serial.println(" dbm");
      lcd.setCursor(19, 0);
      if(rssi> (-50)){
        lcd.write(5);
      }else if(rssi> (-60)){
        lcd.write(4);
      }else if(rssi> (-70)){
        lcd.write(3);
      }else if(rssi> (-80)){
        lcd.write(2);
      }else if(rssi> (-90)){
        lcd.write(1);
      }else;

      if (!client.connected()) {
        reconnect();
      }else{
        publishSensorData();
      }

    }else{
      lcd.setCursor(19, 0);
      lcd.write(0);      
    }

    Serial.print("Pump state:");
    Serial.print(currentState);
    Serial.print(", time:");
    Serial.println(elapsed/1000);
  }

  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    processCommand(cmd);
  }

  if (currentState != STATE_IDLE) {
    unsigned long now = millis();
    elapsed = now - stateStartTime;

    switch (currentState) {
      case STATE_PUMP:
        if (elapsed >= PUMP_DURATION) {
          // 抽水时间到，停止抽水，切换到排水
          stopState();  // 停止当前动作
          // 根据流程决定下一状态（理论上主流程才可能在此，但安全处理）
          if (currentProcess == 1) {
            changeState(STATE_WATER_DRAIN);
          } else {
            // 异常情况，回到空闲
            changeState(STATE_IDLE);
            currentProcess = 0;
          }
        }
        break;

      case STATE_WATER_DRAIN:
        if (elapsed >= WATER_DRAIN_DURATION) {
          // 排水时间到，停止排水，切换到排空气
          stopState();
          changeState(STATE_AIR_RELEASE);
          // 流程类型不变（主流程或强制排水都进入排空气）
        }
        break;

      case STATE_AIR_RELEASE:
        if (elapsed >= AIR_RELEASE_DURATION) {
          // 排空气时间到，流程结束，回到空闲
          stopState();
          changeState(STATE_IDLE);
          currentProcess = 0;  // 清除流程标记
          elapsed = 0; //计时清零
        }
        break;

      default:
        break;
    }
  }
}
