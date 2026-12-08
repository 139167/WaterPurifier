// 你只需要改这 2 个电阻值！！
const float R1 = 100000.0;  // 接 12V+ 的电阻 100k
const float R2 = 30000.0;   // 接 GND 的电阻 b 30k

const int ADC_PIN = 34;     // 用 ADC 引脚（34、35、32、33 都可以）

void setup() {
  Serial.begin(115200);
}

void loop() {
  // 读取 ADC（多次采样更稳定）
  int adcVal = analogRead(ADC_PIN);
  
  // 计算 ADC 引脚电压（0~3.3V）
  float voltageADC = adcVal * 3.3 / 4095.0;

  // 计算真实 12V 电压（通用分压公式）
  float realVoltage = voltageADC * (R1 + R2) / R2;

  // 串口输出结果
  Serial.print("ADC原始值: ");
  Serial.print(adcVal);
  Serial.print("   测量电压: ");
  Serial.print(realVoltage, 2);
  Serial.println(" V");

  delay(500);
}