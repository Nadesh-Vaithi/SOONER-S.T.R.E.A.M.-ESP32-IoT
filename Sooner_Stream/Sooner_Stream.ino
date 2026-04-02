/*
 * SOONER SENSE - ESP32 Sensor Dashboard
 * WiFi AP:  SOONER STREAM NETWORK / soonerSense -> http://soonerstream.local
 * WiFi STA: TulsaVeedu -> http://soonerstream.local
 * Both networks: http://soonerstream.local
 * Set SENSOR_xxx flags true to enable each sensor
 */



#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Wire.h>
#include <DHT.h>
#include <Adafruit_BMP280.h>
#include <BH1750.h>
#include <Adafruit_VEML6070.h>
#include <HardwareSerial.h>

// ── SENSOR FLAGS - set true when physically wired ───────────
#define SENSOR_DHT        true
#define SENSOR_BMP        true //BMP280 I2C
#define SENSOR_RAIN       true
#define SENSOR_LIGHTNING  false //PARTS NOT YET ORDERED
#define SENSOR_WIND       false //PARTS NOT YET ORDERED
#define SENSOR_MQ135      true
#define SENSOR_CO2        true //CCS811 I2C
#define SENSOR_DUST       false //not the right device
#define SENSOR_TDS        true
#define SENSOR_SOIL       true
#define SENSOR_VIBRATION  true
#define SENSOR_SOUND      true
#define SENSOR_LIGHT      true //BH1750 I2C
#define SENSOR_UV         false

// ── PINS ─────────────────────────────────────────────────────
#define PIN_DHT        26
#define PIN_RAIN       34
#define PIN_WIND       35
#define PIN_MQ135      32
#define PIN_DUST_LED   25
#define PIN_DUST_VO    33
#define PIN_TDS        36
#define PIN_SOIL       39
#define PIN_VIBRATION  27
#define PIN_SOUND      14
#define PIN_LED        2
#define DHTTYPE        DHT11

// Traffic light pins
#define LED_GREEN  12
#define LED_YELLOW  2
#define LED_RED    15

// ── WIFI ─────────────────────────────────────────────────────
const char* SSID     = "SOONER STREAM NETWORK";      // AP name (your device hotspot)
const char* PASSWORD = "soonerStream";        // AP password
const char* LOCATION = "Boulder, CO";        // <-- change this before flashing
const byte  DNS_PORT = 53;

// ── DUAL MODE: connect to existing WiFi for AI chat ──────────
// Leave STA_SSID empty "" to run AP-only mode
const char* STA_SSID = "Namma Veedu";         // <-- your home/hotspot WiFi name
const char* STA_PASS = "Villupuram_605602";        // <-- your home/hotspot WiFi password
bool staConnected = false;

// ── THRESHOLDS ───────────────────────────────────────────────
#define THRESH_CO2      1000
#define THRESH_AQI       150
#define THRESH_UV          6
#define THRESH_SOUND      85
#define THRESH_SOIL_DRY   25

// ── OBJECTS ──────────────────────────────────────────────────
DHT               dht(PIN_DHT, DHTTYPE);
Adafruit_BMP280   bmp;
BH1750            lightMeter;
Adafruit_VEML6070 uvSensor;
HardwareSerial    co2Serial(2);
WebServer         server(80);
DNSServer         dnsServer;

// ── HISTORY ──────────────────────────────────────────────────
#define MAX_PTS 30
int   histCount = 0;
long  histTime[MAX_PTS];
float histTemp[MAX_PTS];
float histHum[MAX_PTS];
int   histRain[MAX_PTS];
float histPres[MAX_PTS];
float histWind[MAX_PTS];
int   histAQI[MAX_PTS];
int   histCO2[MAX_PTS];
float histDust[MAX_PTS];
int   histTDS[MAX_PTS];
int   histSoil[MAX_PTS];
int   histSound[MAX_PTS];
float histLight[MAX_PTS];
int   histUV[MAX_PTS];

// ── LIVE VALUES ──────────────────────────────────────────────
float valTemp=0, valHum=0;
int   valRain=0;
bool  valLightning=false;
float valLightningKm=0, valPres=1013, valWind=0;
int   valAQI=0, valCO2=400;
float valDust=0;
int   valTDS=0, valSoil=0, valSound=0, valUV=0;
float valLight=0;
bool  valVib=false;

volatile int windPulses=0;
unsigned long startTime=0, lastRead=0, lastWind=0;
#define READ_INTERVAL 2000

void IRAM_ATTR windISR(){ windPulses++; }

// ── CAPTIVE PORTAL ───────────────────────────────────────────
void handleCaptive(){
  server.sendHeader("Location","http://192.168.4.1/",true);
  server.send(302,"text/plain","");
}
void handleHotspot(){
  server.send(200,"text/html","<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
}

// ── CO2 ──────────────────────────────────────────────────────
int readCO2(){
  byte cmd[9]={0xFF,0x01,0x86,0,0,0,0,0,0x79};
  co2Serial.write(cmd,9); delay(100);
  if(co2Serial.available()>=9){
    byte r[9]; co2Serial.readBytes(r,9);
    if(r[0]==0xFF&&r[1]==0x86) return (r[2]<<8)|r[3];
  }
  return valCO2;
}

// ── DUST ─────────────────────────────────────────────────────
float readDust(){
  digitalWrite(PIN_DUST_LED,LOW); delayMicroseconds(280);
  int raw=analogRead(PIN_DUST_VO); delayMicroseconds(40);
  digitalWrite(PIN_DUST_LED,HIGH); delayMicroseconds(9680);
  float v=raw*(3.3f/4095.0f);
  if(v>2.8f) return 0.0f;
  float d=(v-0.9f)/0.5f*100.0f;
  return d<0.0f?0.0f:d;
}

// ── WIND ─────────────────────────────────────────────────────
float calcWind(){
  unsigned long el=millis()-lastWind;
  float s=(windPulses/(el/1000.0f))*2.4f*2.237f;
  windPulses=0; lastWind=millis(); return s;
}

// ── READ ALL ─────────────────────────────────────────────────
void readAll(){
  if(SENSOR_DHT){
    for(int i=0;i<3;i++){float t=dht.readTemperature();if(!isnan(t)&&t!=0){valTemp=t*9.0f/5.0f+32.0f;break;}delay(100);}
    for(int i=0;i<3;i++){float h=dht.readHumidity();if(!isnan(h)&&h!=0){valHum=h;break;}delay(100);}
  }
  if(SENSOR_BMP){float p=bmp.readPressure()/100.0f;if(p>800&&p<1200)valPres=p;}
  if(SENSOR_RAIN) valRain=analogRead(PIN_RAIN);
  if(SENSOR_WIND) valWind=calcWind();
  if(SENSOR_MQ135){long s=0;for(int i=0;i<5;i++){s+=analogRead(PIN_MQ135);delay(5);}int r=s/5;valAQI=constrain(r<2800?0:(int)map(r,2800,4095,0,500),0,500);}
  if(SENSOR_CO2)  valCO2=readCO2();
  if(SENSOR_DUST) valDust=readDust();
  if(SENSOR_TDS){
    long s=0;for(int i=0;i<10;i++){s+=analogRead(PIN_TDS);delay(2);}
    float raw=s/10.0f,v=raw*3.3f/4095.0f,cc=1.0f+0.02f*(valTemp>0?valTemp-25.0f:0.0f);
    float cv=v/cc;int t=(int)((133.42f*cv*cv*cv-255.86f*cv*cv+857.39f*cv)*0.5f);
    valTDS=raw<100?0:(t<0?0:t);
  }
  if(SENSOR_SOIL) valSoil=constrain((int)map(analogRead(PIN_SOIL),2600,800,0,100),0,100);
  if(SENSOR_VIBRATION) valVib=digitalRead(PIN_VIBRATION)==HIGH;
if(SENSOR_SOUND){
  int maxVal=0;
  unsigned long start=millis();
  while(millis()-start < 20){
    int r=analogRead(PIN_SOUND);
    if(r>maxVal) maxVal=r;
  }
  valSound=maxVal<30?30:constrain((int)map(maxVal,30,150,40,120),40,120);
}  if(SENSOR_LIGHT){float l=lightMeter.readLightLevel();if(l>=0)valLight=l;}
  if(SENSOR_UV){
    uint16_t r=uvSensor.readUV();
    if(r==0xFFFF)valUV=0;
    else{valUV=r<560?0:r<1120?1:r<1494?2:r<2054?3:r<2614?4:r<3107?5:r<3667?6:r<4227?7:r<4787?8:r<5387?9:r<5947?10:11;}
  }
  long ts=(millis()-startTime)/1000;
  if(histCount<MAX_PTS){
    int i=histCount;
    histTime[i]=ts;histTemp[i]=valTemp;histHum[i]=valHum;
    histRain[i]=valRain;histPres[i]=valPres;histWind[i]=valWind;
    histAQI[i]=valAQI;histCO2[i]=valCO2;histDust[i]=valDust;
    histTDS[i]=valTDS;histSoil[i]=valSoil;histSound[i]=valSound;
    histLight[i]=valLight;histUV[i]=valUV;
    histCount++;
  } else {
    for(int i=0;i<MAX_PTS-1;i++){
      histTime[i]=histTime[i+1];histTemp[i]=histTemp[i+1];
      histHum[i]=histHum[i+1];histRain[i]=histRain[i+1];histPres[i]=histPres[i+1];
      histWind[i]=histWind[i+1];histAQI[i]=histAQI[i+1];histCO2[i]=histCO2[i+1];
      histDust[i]=histDust[i+1];histTDS[i]=histTDS[i+1];histSoil[i]=histSoil[i+1];
      histSound[i]=histSound[i+1];histLight[i]=histLight[i+1];histUV[i]=histUV[i+1];
    }
    int l=MAX_PTS-1;
    histTime[l]=ts;histTemp[l]=valTemp;histHum[l]=valHum;
    histRain[l]=valRain;histPres[l]=valPres;histWind[l]=valWind;
    histAQI[l]=valAQI;histCO2[l]=valCO2;histDust[l]=valDust;
    histTDS[l]=valTDS;histSoil[l]=valSoil;histSound[l]=valSound;
    histLight[l]=valLight;histUV[l]=valUV;
  }
  // Yellow on while reading
digitalWrite(LED_YELLOW, HIGH);
// Red if any sensor failed
if(valTemp==0 || valHum==0 || isnan(valTemp) || isnan(valHum)){
  digitalWrite(LED_RED, HIGH);
  digitalWrite(LED_GREEN, LOW);
} else {
  digitalWrite(LED_RED, LOW);
  digitalWrite(LED_GREEN, HIGH);
}
digitalWrite(LED_YELLOW, LOW);
}

// ── JSON HELPERS ─────────────────────────────────────────────
String jArrF(const char* k,float* a,int n,unsigned int d){
  String s="\"";s+=k;s+="\":[";
  for(int i=0;i<n;i++){s+=String(a[i],(unsigned int)d);if(i<n-1)s+=",";}
  s+="]";return s;
}
String jArrI(const char* k,int* a,int n){
  String s="\"";s+=k;s+="\":[";
  for(int i=0;i<n;i++){s+=String((int)a[i]);if(i<n-1)s+=",";}
  s+="]";return s;
}
String jArrL(const char* k,long* a,int n){
  String s="\"";s+=k;s+="\":[";
  for(int i=0;i<n;i++){s+=String((long)a[i]);if(i<n-1)s+=",";}
  s+="]";return s;
}

// ── ALERTS ───────────────────────────────────────────────────
String buildAlerts(){
  String a="[";bool f=true;
  auto add=[&](String msg,String lvl){if(!f)a+=",";a+="{\"msg\":\""+msg+"\",\"level\":\""+lvl+"\"}";f=false;};
  #ifdef SENSOR_LIGHTNING
  if(valLightning) add("Lightning detected "+String(valLightningKm*0.6214f,1)+" mi away — seek shelter immediately","danger");
  #endif
  #ifdef SENSOR_CO2
  if(valCO2>1500) add("CO2 critical: "+String(valCO2)+" ppm — ventilate immediately","danger");
  else if(valCO2>THRESH_CO2) add("CO2 elevated: "+String(valCO2)+" ppm — above safe threshold of "+String(THRESH_CO2)+" ppm","warn");
  #endif
  #ifdef SENSOR_MQ135
  if(valAQI>150) add("Air quality unhealthy: AQI "+String(valAQI)+" — limit outdoor exposure","danger");
  else if(valAQI>THRESH_AQI) add("Air quality moderate: AQI "+String(valAQI)+" — sensitive groups affected","warn");
  #endif
  #ifdef SENSOR_UV
  if(valUV>=8) add("UV very high: index "+String(valUV)+" — minimize sun exposure","danger");
  else if(valUV>=THRESH_UV) add("UV elevated: index "+String(valUV)+" — sun protection recommended","warn");
  #endif
  #ifdef SENSOR_SOUND
  if(valSound>THRESH_SOUND) add("Loud environment: "+String(valSound)+" dB — hearing protection advised above 85 dB","warn");
  #endif
  #ifdef SENSOR_VIBRATION
  if(valVib) add("Vibration detected — physical shock or movement sensed","warn");
  #endif
  #ifdef SENSOR_RAIN
  if(valRain<500) add("Heavy rain detected — sensor fully wet","info");
  else if(valRain<2000) add("Rain detected — surface moisture present","info");
  #endif
  #ifdef SENSOR_SOIL
  if(valSoil<THRESH_SOIL_DRY) add("Soil moisture low: "+String(valSoil)+"% — watering needed below 25%","warn");
  else if(valSoil>80) add("Soil waterlogged: "+String(valSoil)+"% — risk of root damage","warn");
  #endif
  #ifdef SENSOR_TDS
  if(valTDS>600) add("Water quality poor: "+String(valTDS)+" ppm TDS — above acceptable limit","warn");
  #endif
  #ifdef SENSOR_DUST
  if(valDust>75) add("Dust level high: "+String(valDust,0)+" ug/m3 — unhealthy air particulates","danger");
  else if(valDust>35) add("Dust moderate: "+String(valDust,0)+" ug/m3 — sensitive individuals affected","warn");
  #endif
  a+="]";return a;
}

// ── /data ENDPOINT ───────────────────────────────────────────
void handleData(){
  String j="{";
  j+="\"flags\":{\"dht\":"+(String)(SENSOR_DHT?"true":"false");
    j+=",\"bmp\":"+(String)(SENSOR_BMP?"true":"false");
  j+=",\"rain\":"+(String)(SENSOR_RAIN?"true":"false");
  j+=",\"lightning\":"+(String)(SENSOR_LIGHTNING?"true":"false");
  j+=",\"wind\":"+(String)(SENSOR_WIND?"true":"false");
  j+=",\"mq135\":"+(String)(SENSOR_MQ135?"true":"false");
  j+=",\"co2\":"+(String)(SENSOR_CO2?"true":"false");
  j+=",\"dust\":"+(String)(SENSOR_DUST?"true":"false");
  j+=",\"tds\":"+(String)(SENSOR_TDS?"true":"false");
  j+=",\"soil\":"+(String)(SENSOR_SOIL?"true":"false");
  j+=",\"vibration\":"+(String)(SENSOR_VIBRATION?"true":"false");
  j+=",\"sound\":"+(String)(SENSOR_SOUND?"true":"false");
  j+=",\"light\":"+(String)(SENSOR_LIGHT?"true":"false");
  j+=",\"uv\":"+(String)(SENSOR_UV?"true":"false")+"},";
  j+="\"temp\":"+String(valTemp,1)+",\"hum\":"+String(valHum,1)+",";
  j+="\"rain\":"+String(valRain)+",\"lightning\":"+(String)(valLightning?"true":"false")+",\"lightningKm\":"+String(valLightningKm,1)+",";
  j+="\"pres\":"+String(valPres,1)+",\"wind\":"+String(valWind,1)+",";
  j+="\"aqi\":"+String(valAQI)+",\"co2\":"+String(valCO2)+",\"dust\":"+String(valDust,1)+",";
  j+="\"tds\":"+String(valTDS)+",\"soil\":"+String(valSoil)+",";
  j+="\"vib\":"+(String)(valVib?"true":"false")+",\"sound\":"+String(valSound)+",\"light\":"+String(valLight,1)+",\"uv\":"+String(valUV)+",";
  j+="\"uptime\":"+String((millis()-startTime)/1000)+",";
  j+="\"alerts\":"+buildAlerts()+",";
  j+="\"pts\":"+String(histCount)+",";
  j+=jArrL("ht",histTime,histCount)+",";
  j+=jArrF("hTemp",histTemp,histCount,1)+",";
    j+=jArrF("hHum",histHum,histCount,1)+",";
  j+=jArrI("hRain",histRain,histCount)+",";
  j+=jArrF("hPres",histPres,histCount,1)+",";
  j+=jArrF("hWind",histWind,histCount,1)+",";
  j+=jArrI("hAQI",histAQI,histCount)+",";
  j+=jArrI("hCO2",histCO2,histCount)+",";
  j+=jArrF("hDust",histDust,histCount,1)+",";
  j+=jArrI("hTDS",histTDS,histCount)+",";
  j+=jArrI("hSoil",histSoil,histCount)+",";
  j+=jArrI("hSound",histSound,histCount)+",";
  j+=jArrF("hLight",histLight,histCount,1)+",";
  j+=jArrI("hUV",histUV,histCount);
  j+="}";
  server.sendHeader("Access-Control-Allow-Origin","*");
  server.send(200,"application/json",j);
}

// ═══════════════════════════════════════════════════════════
//  HTML PAGE
// ═══════════════════════════════════════════════════════════
void handleRoot(){
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200,"text/html; charset=utf-8","");
  server.sendContent(R"rawliteral(<!DOCTYPE html><html><head><meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,viewport-fit=cover"><meta name="apple-mobile-web-app-capable" content="yes"><meta name="apple-mobile-web-app-status-bar-style" content="black-translucent"><title>SOONER STREAM</title><style>*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent}body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;background:var(--bg,#0e0808);color:var(--txt,#fff);max-width:430px;margin:0 auto;padding-bottom:80px;transition:background .25s,color .25s}body.dark{background:#0e0808;color:#fff}body.dark .hdr,.dark .cat-tabs,.dark .bot-nav{background:#0e0808}body.dark .cat-tabs{background:#130a0a!important;margin:14px 0 0!important;border-radius:0!important;box-shadow:none!important;border-top:0.5px solid rgba(255,255,255,.07)!important;border-bottom:0.5px solid rgba(255,255,255,.07)!important}body.dark .bot-nav{background:#0e0808}body.dark .page,.dark .sensor-card{color:#fff}body.dark .sensor-card{background:rgba(255,255,255,0.04)!important;border-color:rgba(255,255,255,0.08)!important}body.dark .pg-title{color:#fff!important}body.dark .pg-sub{color:rgba(255,255,255,0.4)!important}body.dark .gstat{background:rgba(255,255,255,0.06)!important;border:0.5px solid rgba(255,255,255,0.08)!important}body.dark .gstat-lbl{color:rgba(255,255,255,0.4)!important}body.dark .gstat-val{color:#fff!important}body.dark #gStatNow{background:#b91c1c!important}body.dark #gStatNow .gstat-lbl{color:rgba(255,255,255,0.7)!important}body.dark #gStatNow .gstat-val{color:#fff!important}body.dark .gpill{background:transparent!important;border:none!important}body.dark .gpill.on{background:transparent!important;border:1.5px solid #f87171!important}body.dark .graph-box{background:rgba(220,38,38,0.05)!important}body.dark #aiOverlay{background:#111!important}body.dark #aiOverlay input{background:rgba(255,255,255,0.06)!important;color:#fff!important;border-color:transparent!important}body.dark #aiBackdrop{background:rgba(0,0,0,0.75)!important}body.dark #aiOverlay .ai-input-wrap{background:rgba(255,255,255,0.06)!important}body.dark #ovSumText{color:#fff!important}body.dark #ovSumTime{color:rgba(255,255,255,0.35)!important}body.dark #alertCount{background:rgba(22,163,74,0.15)!important}body.dark #logCount{background:rgba(185,28,28,0.2)!important;color:#f87171!important}body.dark .no-alert{color:rgba(255,255,255,0.3)!important}.hdr{padding:13px 16px 0;display:flex;align-items:flex-start;justify-content:space-between;gap:10px}.eyebrow{font-size:5px;color:rgba(220,38,38,0.6);letter-spacing:0.5px;text-transform:uppercase;margin-bottom:3px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;max-width:100%}.title{font-size:35px;font-weight:900;color:#fff;letter-spacing:-1.5px;line-height:1;white-space:nowrap}.cat-tabs{display:flex;background:#130a0a;border-top:0.5px solid rgba(255,255,255,.07);border-bottom:0.5px solid rgba(255,255,255,.07);margin-top:14px;overflow-x:hidden;scrollbar-width:none;padding:0 16px 0 0}.cat-tabs::-webkit-scrollbar{display:none}.cat-tab{flex:1 1 0;width:0;padding:10px 0;font-size:10px;color:rgba(255,255,255,.55);text-transform:uppercase;letter-spacing:0.5px;cursor:pointer;white-space:nowrap;border-bottom:2px solid transparent;transition:color .15s,border-color .15s;text-align:center;overflow:hidden;text-overflow:ellipsis}.big{font-size:52px;font-weight:900;color:#fff;line-height:0.85;letter-spacing:-3px}.big-unit{font-size:16px;font-weight:400;color:rgba(255,255,255,.3);letter-spacing:0}.big-label{font-size:8px;color:rgba(255,255,255,.22);text-transform:uppercase;letter-spacing:1px;margin:5px 0 4px}.nc-badge{font-size:11px;color:rgba(255,255,255,.2);background:rgba(255,255,255,.05);border:0.5px solid rgba(255,255,255,.1);border-radius:6px;padding:3px 8px;display:inline-block;margin-bottom:8px}.sec-title{font-size:10px;font-weight:700;color:rgba(255,255,255,.2);text-transform:uppercase;letter-spacing:1px;margin:16px 0 8px;padding-top:14px;border-top:0.5px solid rgba(255,255,255,.06)}.sum-grid{display:grid;grid-template-columns:1fr 1fr;gap:5px;margin:7px 0 5px}.sum-card{background:rgba(255,255,255,.04);border:0.5px solid rgba(255,255,255,.08);border-radius:8px;padding:6px 8px}.sum-card.hi{background:rgba(220,38,38,0.07);border-color:rgba(220,38,38,.25)}.sum-lbl{font-size:7px;color:rgba(255,255,255,.28);text-transform:uppercase;letter-spacing:0.4px}.sum-val{font-size:15px;font-weight:900;color:#fff;margin-top:2px}.sum-card.hi .sum-val{color:#dc2626}.sum-sub{font-size:7px;color:rgba(255,255,255,.2);margin-top:1px}.graph-box{margin:6px -10px 0;background:rgba(220,38,38,0.04);border-top:0.5px solid rgba(220,38,38,.15);border-bottom:0.5px solid rgba(220,38,38,.15);position:relative;height:180px}.graph-box canvas{position:absolute;top:0;left:0;width:100%;height:100%}.graph-title{font-size:7px;font-weight:700;color:rgba(220,38,38,0.6);text-transform:uppercase;letter-spacing:1px;margin:8px 0 4px;padding-left:2px}.explain{padding:10px 0 8px;border-bottom:0.5px solid rgba(255,255,255,.06);margin-bottom:6px}.explain-row{display:flex;justify-content:space-between;align-items:baseline;gap:8px;padding:3px 0;border-bottom:0.5px solid rgba(255,255,255,.04)}.explain-row:last-child{border-bottom:none}.explain-key{font-size:7px;color:rgba(255,255,255,.28);flex-shrink:0;min-width:0}.explain-val{font-size:7px;color:rgba(255,255,255,0.55);text-align:right;font-weight:500}.chips{display:flex;gap:8px;margin:10px 0 6px}.alert-item{display:flex;align-items:center;gap:10px;padding:10px 12px;margin-bottom:7px}.alert-item.danger{background:rgba(239,68,68,0.1);border-left:2px solid #ef4444}.alert-item.warn{background:rgba(251,146,60,0.08);border-left:2px solid #fb923c}.alert-item.info{background:rgba(34,197,94,0.07);border-left:2px solid #22c55e}.alert-txt{font-size:11px;line-height:1.4}.alert-time{font-size:9px;opacity:0.55;margin-top:3px;font-family:monospace}.alert-item.danger .alert-txt{color:#fca5a5}.alert-item.warn .alert-txt{color:#fdba74}.alert-item.info .alert-txt{color:#86efac}.no-alert{font-size:11px;color:rgba(255,255,255,.2);padding:10px 0}.log-wrap{overflow-x:auto;-webkit-overflow-scrolling:touch;margin:0 -16px}table{border-collapse:collapse;font-size:9px;width:max-content;min-width:100%}th{background:#130a0a;color:rgba(220,38,38,0.7);text-transform:uppercase;letter-spacing:0.5px;padding:7px 10px;text-align:right;white-space:nowrap;border-bottom:0.5px solid rgba(255,255,255,.08)}th:first-child{text-align:left}td{padding:6px 10px;text-align:right;color:rgba(255,255,255,.5);border-bottom:0.5px solid rgba(255,255,255,.04);white-space:nowrap}td:first-child{text-align:left;color:rgba(220,38,38,0.6);font-weight:700}.gsel-title{font-size:10px;color:rgba(255,255,255,.2);text-transform:uppercase;letter-spacing:1px;margin:10px 0 6px}.gsel-row{display:flex;gap:7px;flex-wrap:wrap;margin-bottom:8px}.gpill{background:transparent;border:none;border-radius:10px;cursor:pointer}.gpill.on{background:transparent;border:1.5px solid #b91c1c}.gpill.nc{opacity:0.3;cursor:default}.full-graph{margin:0 -16px;background:rgba(220,38,38,0.04);border-top:0.5px solid rgba(220,38,38,.15);border-bottom:0.5px solid rgba(220,38,38,.15);position:relative;height:280px}.full-graph canvas{position:absolute;top:0;left:0;width:100%;height:100%;z-index:1}.gstats{display:flex;gap:6px;margin:10px 0}.gstat{flex:1;background:rgba(255,255,255,.04);border-radius:7px;padding:5px 4px;text-align:center}.gstat-lbl{font-size:6px;color:rgba(255,255,255,.25);text-transform:uppercase;letter-spacing:0.5px}.gstat-val{font-size:12px;font-weight:900;color:#fff;margin-top:1px}.bot-nav{position:fixed;bottom:0;left:50%;transform:translateX(-50%);width:100%;max-width:430px;display:flex;background:#0e0808;border-top:0.5px solid rgba(255,255,255,.08);z-index:100;padding-bottom:env(safe-area-inset-bottom)}.nav-btn{flex:1;padding:10px 4px 8px;text-align:center;font-size:9px;color:rgba(255,255,255,.2);text-transform:uppercase;letter-spacing:0.6px;cursor:pointer;border-top:1.5px solid transparent;transition:color .15s}.nav-btn.on{color:#dc2626;border-top-color:#dc2626}body.light{background:#faf5ee!important;color:#1c0a0a!important}body.light .hdr{background:#b91c1c!important;padding:13px 16px 12px!important}body.light .eyebrow{color:rgba(255,255,255,0.9)!important;opacity:1!important}body.light .title{color:#fff!important}body.light .live-pill{background:rgba(255,255,255,.18)!important;border-color:rgba(255,255,255,.3)!important;color:#fff!important}body.light .live-dot{background:#fff!important}body.light .live-dot::after{border-color:#fff!important}body.light #themeBtn{background:rgba(0,0,0,.2)!important;border-color:rgba(0,0,0,.1)!important;color:rgba(255,255,255,0.65)!important}body.light .cat-tabs{background:#fff!important;border-color:transparent!important;margin:0!important;border-radius:0!important;box-shadow:none!important;position:static!important;border-top:0.5px solid rgba(0,0,0,0.08)!important;border-bottom:0.5px solid rgba(0,0,0,0.08)!important;overflow-x:hidden!important;padding:0 16px 0 0!important}body.light .cat-tab{color:rgba(0,0,0,0.55)!important;font-weight:600!important;padding:10px 0!important}
body.light .cat-tab.on{color:#b91c1c!important;font-weight:700!important;border-bottom-color:#b91c1c!important}body.light .bot-nav{background:#f0e6d6!important;border-color:rgba(0,0,0,.08)!important}body.light .nav-btn{color:rgba(0,0,0,.3)!important}body.light .nav-btn.on{color:#b91c1c!important;border-top-color:#b91c1c!important}body.light .page{color:#1c0a0a!important;padding-top:14px!important}body.light .sensor-card{background:#fff!important;border-color:rgba(185,28,28,0.15)!important;box-shadow:0 10px 30px rgba(0,0,0,.08)!important;color:#1c0a0a!important}body.light .sensor-card.col-crimson{background:#fff!important;border-color:rgba(185,28,28,0.18)!important}body.light .sensor-card.col-teal{border-color:rgba(45,212,191,.25)}body.light .card-hdr{color:rgba(185,28,28,0.7)!important;border-bottom-color:rgba(185,28,28,0.1)!important}body.light .col-teal .card-hdr{color:rgba(20,184,166,0.7)!important}body.light .col-crimson .big{color:#991b1b!important}body.light .big-unit{color:rgba(185,28,28,0.4)!important}body.light .big-label{color:rgba(0,0,0,0.38)!important}body.light .sec-title{color:rgba(0,0,0,0.38)!important;border-top-color:rgba(0,0,0,.08)!important}body.light .nc-badge{color:rgba(0,0,0,.4)!important;background:rgba(0,0,0,0.05)!important;border-color:rgba(0,0,0,.1)!important}body.light .sum-card{background:#f5f0eb!important;border-color:rgba(0,0,0,.08)!important}body.light .sum-card.hi{background:rgba(185,28,28,0.07)!important;border-color:rgba(185,28,28,0.2)!important}body.light .sum-lbl{color:rgba(0,0,0,.4)!important}body.light .sum-val{color:#1c0a0a!important}body.light .sum-card.hi .sum-val{color:#b91c1c!important}body.light .sum-sub{color:rgba(0,0,0,0.32)!important}body.light .chip{background:#fff!important;border-color:rgba(0,0,0,.09)!important;box-shadow:0 4px 14px rgba(0,0,0,.06)!important}body.light .chip.hi{background:rgba(185,28,28,0.07)!important;border-color:rgba(185,28,28,0.2)!important}body.light .chip-lbl{color:rgba(0,0,0,.4)!important}body.light .chip.hi .chip-lbl{color:rgba(185,28,28,0.65)!important}body.light .chip-val{color:#1c0a0a!important}body.light .chip.hi .chip-val{color:#b91c1c!important}body.light .chip-sub{color:rgba(0,0,0,0.32)!important}body.light .graph-box{background:rgba(185,28,28,0.03)!important;border-color:rgba(185,28,28,0.18)!important}body.light .graph-title{color:rgba(185,28,28,0.7)!important}body.light .graph-legend{border-bottom-color:rgba(0,0,0,.08)!important}body.light .graph-legend-name{color:rgba(0,0,0,.45)!important}body.light .graph-legend-stat-lbl{color:rgba(0,0,0,.35)!important}body.light .graph-legend-stat-val{color:#b91c1c!important}body.light .graph-legend-stat-val.now{color:#1c0a0a!important}body.light .graph-ref{border-top-color:rgba(0,0,0,.07)!important}body.light .graph-ref-key{color:rgba(0,0,0,.4)!important}body.light .graph-ref-val{color:rgba(0,0,0,0.65)!important}body.light .readings-hdr{color:rgba(0,0,0,0.38)!important;border-top-color:rgba(0,0,0,.08)!important}body.light .r-name{color:rgba(0,0,0,0.48)!important}body.light .r-track{background:rgba(0,0,0,.09)!important}body.light .r-val{color:rgba(0,0,0,0.55)!important}body.light .explain{border-bottom-color:rgba(0,0,0,.07)!important}body.light .explain-row{border-bottom-color:rgba(0,0,0,0.05)!important}body.light .explain-key{color:rgba(0,0,0,0.42)!important;font-size:7px!important}body.light .explain-val{color:rgba(0,0,0,0.68)!important;font-size:7px!important;font-weight:600!important}body.light .alert-item.danger{background:rgba(185,28,28,0.07)!important;border-left-color:#b91c1c!important}body.light .alert-item.warn{background:rgba(217,119,6,0.07)!important;border-left-color:#d97706!important}body.light .alert-item.info{background:rgba(22,163,74,0.06)!important;border-left-color:#16a34a!important}body.light .alert-item.danger .alert-txt{color:#9f1239!important}body.light .alert-item.warn .alert-txt{color:#92400e!important}body.light .alert-item.info .alert-txt{color:#14532d!important}body.light .no-alert{color:rgba(0,0,0,0.32)!important}body.light .pg-title{color:#1c0a0a!important}body.light .pg-sub{color:rgba(0,0,0,0.38)!important}body.light .gsel-title{color:rgba(0,0,0,0.38)!important}body.light .gpill{background:transparent!important;box-shadow:none!important}body.light #gFullTitle{color:rgba(0,0,0,.4)!important;border-top-color:rgba(0,0,0,.08)!important}body.light .full-graph{background:rgba(185,28,28,0.03)!important;border-color:rgba(185,28,28,0.15)!important}body.light .gstat{background:rgba(185,28,28,0.04)!important;border:0.5px solid rgba(185,28,28,0.1)!important}body.light #gStatNow{background:#b91c1c!important}body.light .gstat-lbl{color:rgba(0,0,0,0.4)!important;font-size:6px!important}body.light .gstat-val{color:#b91c1c!important;font-size:12px!important}body.light table th{background:#f0e6d6!important;color:rgba(185,28,28,0.75)!important;border-bottom-color:rgba(0,0,0,.09)!important}body.light table td{color:rgba(0,0,0,0.52)!important;border-bottom-color:rgba(0,0,0,0.05)!important}body.light table td:first-child{color:#b91c1c!important}body.light #cat-all{color:#1c0a0a!important}body.light .all-section-hdr{color:rgba(0,0,0,0.36)!important;border-top-color:rgba(0,0,0,.08)!important}body.light .all-card{background:#fff!important;border-color:rgba(0,0,0,.09)!important;box-shadow:0 6px 20px rgba(0,0,0,.07)!important}body.light .all-card.hi{background:rgba(185,28,28,0.07)!important;border-color:rgba(185,28,28,0.2)!important}body.light .all-clbl{color:rgba(0,0,0,0.38)!important}body.light .all-card.hi .all-clbl{color:rgba(185,28,28,0.65)!important}body.light .all-cval{color:#1c0a0a!important}body.light .all-card.hi .all-cval{color:#b91c1c!important}body.light .all-csub{color:rgba(0,0,0,0.32)!important}
body.light #ovHigh{color:#fca5a5!important}
body.light #ovLow{color:#93c5fd!important}
body.light #ovHum{color:#1d4ed8!important}body.light #ovHum{color:#1d4ed8!important}body.light #ovRain{color:#2563eb!important}body.light #ovRainStatus{color:rgba(0,0,0,0.3)!important}body.light #ovActiveCount{color:#dc2626!important}body.light #ovSoil{color:#0d9488!important}body.light #ovTDS{color:#0f766e!important}body.light #page-graph,body.light #page-alerts,body.light #page-log{padding-top:20px!important}.pg-title{color:#fff}.pg-sub{color:rgba(255,255,255,.22)}.g{color:#dc2626}.w{color:#fb923c}.d{color:#f87171}.page{display:none;padding:14px 16px 0}.page.on{display:block;animation:fadein .18s ease}@keyframes fadein{from{opacity:0;transform:translateX(18px)}to{opacity:1;transform:translateX(0)}}@keyframes fadeinL{from{opacity:0;transform:translateX(-18px)}to{opacity:1;transform:translateX(0)}}.sensor-card{background:rgba(255,255,255,0.03);border:0.5px solid rgba(255,255,255,.07);border-radius:16px;padding:10px 10px 8px;margin-bottom:14px}.sensor-card.col-crimson{border-color:rgba(220,38,38,0.18);background:rgba(220,38,38,.03)}.sensor-card.col-teal{border-color:rgba(45,212,191,.25)}.col-teal .card-hdr{color:rgba(45,212,191,0.6)}.sensor-card.col-blue{border-color:rgba(96,165,250,.25)}.sensor-card.col-purple{border-color:rgba(192,132,252,.25)}.sensor-card.col-red{border-color:rgba(248,113,113,.25)}.sensor-card.col-lime{border-color:rgba(220,38,38,.25)}.sensor-card.col-orange{border-color:rgba(251,146,60,.25)}.card-hdr{font-size:7px;font-weight:700;letter-spacing:1.5px;text-transform:uppercase;margin-bottom:7px;padding-bottom:5px;border-bottom:0.5px solid rgba(255,255,255,.07)}.col-crimson .card-hdr{color:rgba(220,38,38,0.6)}.col-blue .card-hdr{color:rgba(96,165,250,0.6)}.col-purple .card-hdr{color:rgba(192,132,252,0.6)}.col-red .card-hdr{color:rgba(248,113,113,0.6)}.col-lime .card-hdr{color:rgba(220,38,38,0.6)}.col-orange .card-hdr{color:rgba(251,146,60,0.6)}.chip{flex:1;min-width:0;background:rgba(255,255,255,.05);border:0.5px solid rgba(255,255,255,.1);border-radius:12px;padding:12px 10px}.chip.hi{border-color:rgba(220,38,38,0.35);background:rgba(220,38,38,.08)}.chip-lbl{font-size:9px;color:rgba(255,255,255,.3);text-transform:uppercase;letter-spacing:0.5px;margin-bottom:5px}.chip.hi .chip-lbl{color:rgba(220,38,38,0.65)}.chip-val{font-size:22px;font-weight:900;color:#fff;line-height:1}.chip.hi .chip-val{color:#dc2626}.chip-sub{font-size:9px;color:rgba(255,255,255,.22);margin-top:3px}.live-pill{display:flex;align-items:center;gap:5px;background:var(--red-bg,rgba(220,38,38,.1));border:0.5px solid var(--red-bdr,rgba(220,38,38,0.35));border-radius:99px;padding:5px 10px;font-size:9px;color:var(--red,#dc2626);font-weight:600;white-space:nowrap;flex-shrink:0}.live-dot{width:6px;height:6px;border-radius:50%;background:#dc2626;position:relative}.live-dot::after{content:'';position:absolute;inset:-3px;border-radius:50%;border:1.5px solid #dc2626;animation:ring 2s ease-out infinite;opacity:0}@keyframes ring{0%{transform:scale(0.6);opacity:0.8}100%{transform:scale(2.2);opacity:0}}.all-section-hdr{font-size:9px;font-weight:700;color:rgba(255,255,255,.22);text-transform:uppercase;letter-spacing:1.2px;margin:14px 0 8px;padding-top:12px;border-top:0.5px solid rgba(255,255,255,.06)}.all-section-hdr:first-child{margin-top:14px;padding-top:0;border-top:none}.all-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(90px,1fr));gap:8px;margin-bottom:4px}.all-card{background:rgba(255,255,255,.04);border:0.5px solid rgba(255,255,255,.08);border-radius:10px;padding:11px 10px}.all-card.hi{background:rgba(220,38,38,.08);border-color:rgba(220,38,38,0.3)}.all-clbl{font-size:9px;color:rgba(255,255,255,.28);text-transform:uppercase;letter-spacing:0.4px;margin-bottom:5px}.all-card.hi .all-clbl{color:rgba(220,38,38,0.6)}.all-cval{font-size:19px;font-weight:900;color:#fff;line-height:1}.all-card.hi .all-cval{color:#dc2626}.all-csub{font-size:8px;color:rgba(255,255,255,.2);margin-top:3px}.all-nc{opacity:0.3}.graph-legend{padding:6px 2px 6px;border-bottom:0.5px solid rgba(255,255,255,.06);margin-bottom:2px}.graph-legend-top{display:flex;align-items:center;gap:8px;margin-bottom:8px;flex-wrap:wrap}.graph-legend-line{width:18px;height:2px;border-radius:1px;flex-shrink:0}.graph-legend-name{font-size:7px;color:rgba(255,255,255,0.45);flex:1}.graph-legend-stats{display:flex;gap:12px}.graph-legend-stat{text-align:center}.graph-legend-stat-lbl{font-size:8px;color:rgba(255,255,255,.25);text-transform:uppercase;letter-spacing:0.5px}.graph-legend-stat-val{font-size:13px;font-weight:700;color:#dc2626;margin-top:1px}.graph-legend-stat-val.now{color:#fff}.graph-ref{display:grid;grid-template-columns:auto 1fr;gap:3px 12px;padding-top:8px;border-top:0.5px solid rgba(255,255,255,.05)}.graph-ref-key{font-size:7px;color:rgba(255,255,255,.28)}.graph-ref-val{font-size:7px;color:rgba(255,255,255,0.52);text-align:right;font-weight:500}.readings-hdr{font-size:9px;font-weight:700;color:rgba(255,255,255,.22);text-transform:uppercase;letter-spacing:1.2px;margin:16px 0 10px;padding-top:14px;border-top:0.5px solid rgba(255,255,255,.06)}.r-row{display:flex;align-items:center;gap:8px;margin-bottom:6px}.r-name{font-size:9px;color:rgba(255,255,255,.35);width:70px;flex-shrink:0}.r-track{flex:1;height:4px;background:rgba(255,255,255,.07)}.r-fill{height:4px;transition:width .5s ease,background .3s}.r-val{font-size:9px;font-weight:700;color:rgba(255,255,255,.5);width:50px;text-align:right;flex-shrink:0}
/* ── TABS: all non-weather pages ── */







/* Section titles */
body.light .sec-title{color:rgba(0,0,0,.5)!important;border-top-color:rgba(0,0,0,.1)!important}
/* Card headers for all color variants */
body.light .col-blue .card-hdr{color:rgba(37,99,235,.7)!important;border-bottom-color:rgba(37,99,235,.12)!important}
body.light .col-purple .card-hdr{color:rgba(109,40,217,.7)!important;border-bottom-color:rgba(109,40,217,.12)!important}
body.light .col-red .card-hdr{color:rgba(239,68,68,.7)!important;border-bottom-color:rgba(239,68,68,.12)!important}
body.light .col-orange .card-hdr{color:rgba(234,88,12,.7)!important;border-bottom-color:rgba(234,88,12,.12)!important}
body.light .col-lime .card-hdr{color:rgba(22,163,74,.7)!important;border-bottom-color:rgba(22,163,74,.12)!important}
/* Sensor card variants */
body.light .sensor-card.col-blue{border-color:rgba(96,165,250,.25)}
body.light .sensor-card.col-purple{border-color:rgba(192,132,252,.25)}
body.light .sensor-card.col-red{border-color:rgba(248,113,113,.25)}
body.light .sensor-card.col-orange{border-color:rgba(251,146,60,.25)}
body.light .sensor-card.col-lime{background:#f0fdf4!important;border-color:rgba(22,163,74,.18)!important}
/* showCat sets inline styles on graph-box/title - override those */
body.light .graph-box[style]{background:rgba(185,28,28,.03)!important}
body.light .graph-title[style]{color:rgba(185,28,28,.75)!important}
/* Sum card hi variant overrides showCat inline */
body.light .sum-card.hi[style]{background:rgba(185,28,28,.07)!important;border-color:rgba(185,28,28,.2)!important}
body.light .sum-card.hi .sum-val[style]{color:#b91c1c!important}
/* Precip: lightning text */
body.light #hLightning{color:#1e40af!important}
/* Overview "All sensors" eyebrow + title */


/* Overview active count pill */
/* Overview bento - IR temp label under temp card */

/* CO2 card label */


/* Mini grid value text */
/* Graph page full-graph border color from selGraph inline */
body.light .full-graph[style]{background:rgba(185,28,28,.03)!important}
/* Precip tab big numbers */
body.light #hHum{color:#1e40af!important}
/* Atmos */
body.light #hPres{color:#5b21b6!important}
/* Pollution */
body.light #hAQI,body.light #hCO2,body.light #hDust{color:#b91c1c!important}
/* Ground */
body.light #hTDS,body.light #hSoil{color:#b91c1c!important}
/* Hazards */
body.light #hVib,body.light #hSound,body.light #hLight,body.light #hUV{color:#b91c1c!important}
/* All big-unit spans */
body.light .big-unit{color:rgba(185,28,28,.4)!important}
/* Log wrap background */
body.light .log-wrap{background:#faf5ee}
/* No-alert text */
body.light .no-alert{color:rgba(0,0,0,.4)!important}
/* gFullTitle */
body.light #gFullTitle[style]{color:rgba(0,0,0,.45)!important;border-top-color:rgba(0,0,0,.08)!important}

/* ── LIGHT: no white text anywhere outside header ── */












/* overview page same */
/* graph/alerts/log pages */
body.light #page-graph [style*="color:rgba(255,255,255"]{color:rgba(0,0,0,0.5)!important}
body.light #page-graph [style*="color:#fff"]{color:#1c0a0a!important}
body.light #page-alerts [style*="color:#fff"]{color:#1c0a0a!important}
body.light #page-log [style*="color:#fff"]{color:#1c0a0a!important}
/* CSS class based white text */
body.light .graph-legend-stat-val.now{color:#1c0a0a!important}
body.light .graph-legend-name{color:rgba(0,0,0,0.5)!important}
body.light .all-cval{color:#1c0a0a!important}
body.light .all-csub{color:rgba(0,0,0,0.38)!important}
body.light .all-section-hdr{color:rgba(100,20,20,0.5)!important;border-top-color:rgba(0,0,0,0.08)!important}
/* white text in ovRain etc */
/* overview "Overview" title */
/* CO2 card sensor label */
body.light #ovCO2Card [style*="color:rgba(255,255,255"]{color:rgba(0,0,0,0.4)!important}
/* vibration value */
body.light #ovVib{color:#1c0a0a!important}
/* graph page - pills, gsel, gstat */
body.light .gstat-val{color:#b91c1c!important;font-size:12px!important}
body.light #page-graph .gstat-val{color:#b91c1c!important;font-size:12px!important}
/* readings bar r-val */
body.light .r-val{color:rgba(0,0,0,0.6)!important}
body.light .r-name{color:rgba(0,0,0,0.5)!important}
/* sec-title dividers in tabs */
body.light .sec-title{color:rgba(100,20,20,0.55)!important;border-top-color:rgba(0,0,0,0.1)!important}
/* big number label */
body.light .big-label{color:rgba(0,0,0,0.45)!important}
/* card header in all color variants */
body.light .card-hdr{color:rgba(100,20,20,0.7)!important;border-bottom-color:rgba(100,20,20,0.1)!important}
/* no-alert */
body.light .no-alert{color:rgba(0,0,0,0.45)!important}
/* log table */
body.light table td{color:rgba(0,0,0,0.6)!important}
/* overview active count dot */
/* hdr flex align for light - keep pills and btn stacked right */
body.light .hdr{align-items:flex-start!important}

.col-blue .big{color:#60a5fa}
.col-purple .big{color:#c084fc}
.col-red .big{color:#f87171}
.col-orange .big{color:#fb923c}
.col-teal .big{color:#2dd4bf}
.col-blue .big-unit{color:rgba(96,165,250,.4)}
.col-purple .big-unit{color:rgba(192,132,252,.4)}
.col-red .big-unit{color:rgba(248,113,113,.4)}
.col-orange .big-unit{color:rgba(251,146,60,.4)}
.col-teal .big-unit{color:rgba(45,212,191,.4)}
.col-blue .big-label{color:rgba(96,165,250,.45)}
.col-purple .big-label{color:rgba(192,132,252,.45)}
.col-red .big-label{color:rgba(248,113,113,.45)}
.col-orange .big-label{color:rgba(251,146,60,.45)}
.col-teal .big-label{color:rgba(45,212,191,.45)}

body.light .col-blue .big{color:#1d4ed8!important}
body.light .col-purple .big{color:#7c3aed!important}
body.light .col-red .big{color:#dc2626!important}
body.light .col-orange .big{color:#c2410c!important}
body.light .col-teal .big{color:#0d9488!important}
body.light .col-blue .big-unit{color:rgba(29,78,216,.4)!important}
body.light .col-purple .big-unit{color:rgba(124,58,237,.4)!important}
body.light .col-red .big-unit{color:rgba(220,38,38,.4)!important}
body.light .col-orange .big-unit{color:rgba(194,65,12,.4)!important}
body.light .col-teal .big-unit{color:rgba(13,148,136,.4)!important}
body.light .col-blue .big-label{color:rgba(29,78,216,.5)!important}
body.light .col-purple .big-label{color:rgba(124,58,237,.5)!important}
body.light .col-teal .big-label{color:rgba(13,148,136,.5)!important}
body.light .col-orange .big-label{color:rgba(194,65,12,.5)!important}

/* ── LIGHT: bold dark text on all sensor pages ── */
body.light .sum-lbl{color:rgba(0,0,0,0.45)!important;font-weight:600!important}
body.light .sum-val{color:#1a0a0a!important;font-weight:900!important}
body.light .sum-sub{color:rgba(0,0,0,0.4)!important}
body.light .big-label{color:rgba(0,0,0,0.5)!important;font-weight:600!important}
body.light .card-hdr{font-weight:800!important;letter-spacing:1.2px!important}
body.light .r-name{color:rgba(0,0,0,0.55)!important;font-weight:600!important}
body.light .r-val{color:rgba(0,0,0,0.7)!important;font-weight:700!important}
body.light .explain-key{color:rgba(0,0,0,0.5)!important;font-weight:600!important}
body.light .explain-val{color:rgba(0,0,0,0.75)!important;font-weight:600!important}
body.light .graph-ref-key{color:rgba(0,0,0,0.5)!important;font-weight:600!important}
body.light .graph-ref-val{color:rgba(0,0,0,0.72)!important;font-weight:600!important}
body.light .sec-title{color:rgba(0,0,0,0.55)!important;font-weight:700!important}
/* big numbers use card color but darker versions */
body.light .col-blue .big{color:#1e40af!important}
body.light .col-purple .big{color:#5b21b6!important}
body.light .col-red .big{color:#991b1b!important}
body.light .col-orange .big{color:#9a3412!important}
body.light .col-teal .big{color:#0f766e!important}
body.light .col-crimson .big{color:#991b1b!important}
body.light .col-blue .big-unit{color:rgba(30,64,175,0.5)!important}
body.light .col-purple .big-unit{color:rgba(91,33,182,0.5)!important}
body.light .col-teal .big-unit{color:rgba(15,118,110,0.5)!important}
body.light .col-orange .big-unit{color:rgba(154,52,18,0.5)!important}

/* ── LIGHT: overview category rows ── */
/* Row header colors */
/* Row value labels */
/* Dividers between values */
/* Big numbers in rows */
/* Sub labels like ppm, mph */

body.light #hHum{color:#1e40af!important}
body.light #hRainPct{color:#1e40af!important}
body.light #hLightning{color:#1e40af!important}
body.light #hPres{color:#5b21b6!important}
body.light #hWind{color:#5b21b6!important}
body.light #hAQI{color:#991b1b!important}
body.light #hCO2{color:#991b1b!important}
body.light #hDust{color:#991b1b!important}
body.light #hTDS{color:#0f766e!important}
body.light #hSoil{color:#0f766e!important}
body.light #hVib{color:#9a3412!important}
body.light #hSound{color:#9a3412!important}
body.light #hLight{color:#9a3412!important}
body.light #hUV{color:#9a3412!important}
body.light #hTemp{color:#991b1b!important}

/* ── LIGHT: flat overview ── */

/* ── LIGHT: overview ── */

/* ── LIGHT: J1 Category Blocks overview ── */


/* ── LIGHT: overview aesthetic ── */
body.light #ovAQI{color:#15803d!important}

body.light #ovDust{color:rgba(0,0,0,0.7)!important}
body.light #ovPres{color:#7c3aed!important}
body.light #ovPresCond{color:rgba(0,0,0,0.4)!important}
body.light #ovWind{color:rgba(0,0,0,0.75)!important}
body.light #ovRain{color:#2563eb!important}
body.light #ovRainStatus{color:rgba(0,0,0,0.4)!important}
body.light #ovLightning{color:rgba(0,0,0,0.75)!important}
body.light #ovSoil{color:#0d9488!important}
body.light #ovTDS{color:#0f766e!important}
body.light #ovUV{color:#ea580c!important}
body.light #ovUVStatus{color:rgba(0,0,0,0.4)!important}
body.light #ovSound{color:rgba(0,0,0,0.75)!important}
body.light #ovActiveCount{color:#dc2626!important}
body.light .gpill{background:transparent;border:none}
body.light .gpill.on{background:transparent!important;outline:none!important;border:1.5px solid #b91c1c!important}

body.light #ovHum{color:#2563eb!important}







body.light #ovDust{color:rgba(0,0,0,0.75)!important}
body.light #ovWind{color:#1a0a0a!important}
body.light #ovLightning{color:#1a0a0a!important}
body.light #ovSound{color:#1a0a0a!important}


body.light #ovHigh{color:#dc2626!important;font-weight:800!important}
body.light #ovLow{color:#1d4ed8!important;font-weight:800!important}
body.light #ovHum{color:#1d4ed8!important;font-weight:800!important}

/* ── LIGHT: new C3-C overview ── */
body.light #cat-all .sensor-card{background:#fff!important}
body.light #ovFeelDew{color:rgba(185,28,28,0.45)!important}
body.light #ovRangeLabel{color:rgba(185,28,28,0.45)!important}
body.light #ovHigh{color:#b91c1c!important}
body.light #ovLow{color:#1d4ed8!important}
body.light #ovHum{color:#1d4ed8!important}
body.light #ovAQI{color:#15803d!important}

body.light #ovDust{color:#78350f!important}
body.light #ovPres{color:#7c3aed!important}
body.light #ovPressTrend{color:#7c3aed!important}
body.light #ovWind{color:rgba(0,0,0,0.3)!important}
body.light #ovRain{color:#2563eb!important}
body.light #ovRainStatus{color:rgba(0,0,0,0.3)!important}
body.light #ovSoil{color:#0d9488!important}
body.light #ovTDS{color:#0f766e!important}
body.light #ovUV{color:#ea580c!important}
body.light #ovSound{color:#c2410c!important}
body.light #ovActiveCount{color:#dc2626!important}
body.light #ovUptime{color:rgba(0,0,0,0.3)!important}


body.light #ovFeelDew{color:rgba(185,28,28,0.45)!important}
body.light #ovRangeLabel{color:rgba(185,28,28,0.45)!important}
body.light #ovHigh{color:#b91c1c!important}
body.light #ovLow{color:#1d4ed8!important}
body.light #ovHum{color:#1d4ed8!important}
body.light #ovAQI{color:#15803d!important}

body.light #ovDust{color:#78350f!important}
body.light #ovPres{color:#7c3aed!important}
body.light #ovPressTrend{color:#7c3aed!important}
body.light #ovWind{color:rgba(0,0,0,0.3)!important}
body.light #ovRain{color:#2563eb!important}
body.light #ovRainStatus{color:rgba(0,0,0,0.3)!important}
body.light #ovSoil{color:#0d9488!important}
body.light #ovTDS{color:#0f766e!important}
body.light #ovUV{color:#ea580c!important}
body.light #ovSound{color:#c2410c!important}
body.light #ovActiveCount{color:#dc2626!important}
body.light #ovUptime{color:rgba(0,0,0,0.3)!important}
body.light #ovCO2Status,body.light #ovDustStatus,body.light #ovSoilStatus,body.light #ovTDSStatus,body.light #ovUVStatus,body.light #ovSoundStatus,body.light #ovLightning{color:inherit!important}

/* ── LIGHT: overview C3-C precise overrides ── */
body.light #ovTemp{color:#1c0a0a!important}
body.light #ovHigh{color:#b91c1c!important}
body.light #ovLow{color:#1d4ed8!important}
body.light #ovHum{color:#1d4ed8!important}
body.light #ovAQI{color:#15803d!important}
body.light #ovAQIStatus{color:#fff!important}
body.light #ovCO2{color:#dc2626!important}
body.light #ovDust{color:#78350f!important}
body.light #ovPres{color:#7c3aed!important}
body.light #ovPressTrend{color:#7c3aed!important}
body.light #ovRain{color:#2563eb!important}
body.light #ovSoil{color:#0d9488!important}
body.light #ovTDS{color:#0f766e!important}
body.light #ovUV{color:#ea580c!important}
body.light #ovSound{color:#c2410c!important}
body.light #ovActiveCount{color:#dc2626!important}
/* keep sensor/graph tabs working in light mode */
body.light .sensor-card *[style*="color:rgba(255,255,255"]{color:rgba(0,0,0,0.5)!important}
body.light .sensor-card *[style*="color:#fff"]{color:#1c0a0a!important}body.light .sensor-card span[style*="color:#fff"]{color:#fff!important}
body.light #page-graph [style*="color:rgba(255,255,255"]{color:rgba(0,0,0,0.5)!important}
body.light #page-graph [style*="color:#fff"]{color:#1c0a0a!important}
body.light #page-alerts [style*="color:#fff"]{color:#1c0a0a!important}
body.light #page-log [style*="color:#fff"]{color:#1c0a0a!important}
</style></head>)rawliteral");
  server.sendContent(R"rawliteral(<body class="light"><div class="hdr"><div style="min-width:0;flex:1;"><div class="eyebrow">Sensor Technologies for Real-time Environmental Analytics and Monitoring</div><div class="title" onclick="navTo('all')" style="cursor:pointer;">SOONER STREAM</div></div><div style="display:flex;flex-direction:column;align-items:flex-end;gap:7px;flex-shrink:0;"><div class="live-pill"><span class="live-dot"></span><span id="liveLabel">Live</span></div><div id="themeBtn" onclick="toggleTheme()" style="display:flex;align-items:center;gap:4px;background:rgba(255,255,255,.07);border:0.3px solid rgba(255,255,255,.15);border-radius:99px;padding:3px 7px;font-size:7px;color:rgba(255,255,255,.5);cursor:pointer;white-space:nowrap;"><svg id="themeIcon" width="9" height="9" viewBox="0 0 16 16" fill="currentColor"><circle cx="8" cy="8" r="4"/><path d="M8 1v2M8 13v2M1 8h2M13 8h2M3.1 3.1l1.4 1.4M11.5 11.5l1.4 1.4M3.1 12.9l1.4-1.4M11.5 4.5l1.4-1.4" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" fill="none"/></svg><span id="themeLabel">Light</span></div></div></div><div class="cat-tabs" id="catTabs"><div class="cat-tab active" data-color="#dc2626" onclick="showCat('all',this)" style="display:flex;align-items:center;justify-content:center;flex:1 1 0"><svg width="13" height="13" viewBox="0 0 24 24" fill="currentColor"><path d="M10 20v-6h4v6h5v-8h3L12 3 2 12h3v8z"/></svg></div><div class="cat-tab" data-color="#dc2626" onclick="showCat('weather',this)">Climate</div><div class="cat-tab" data-color="#60a5fa" onclick="showCat('precip',this)">Rain</div><div class="cat-tab" data-color="#c084fc" onclick="showCat('atmos',this)">Atmos</div><div class="cat-tab" data-color="#f87171" onclick="showCat('pollution',this)" style="flex:0.75 1 0">Air</div><div class="cat-tab" data-color="#dc2626" onclick="showCat('ground',this)">Earth</div><div class="cat-tab" data-color="#fb923c" onclick="showCat('hazards',this)">Hazards</div></div><div class="page on" id="cat-all">
<div style="display:flex;flex-direction:column;padding:0 0 8px;gap:6px;">

<!-- TEMP HERO -->
<div style="background:#fff;border:1px solid rgba(185,28,28,0.25);border-radius:13px;overflow:hidden;cursor:pointer;" onclick="navTo('weather')">
  <div style="background:rgba(185,28,28,0.07);padding:7px 12px;border-bottom:1px solid rgba(185,28,28,0.15);display:flex;justify-content:space-between;align-items:center;">
    <div>
      <div style="font-size:10px;color:rgba(185,28,28,0.7);font-weight:800;letter-spacing:0.5px;line-height:1.4;">)rawliteral");
  server.sendContent(LOCATION);
server.sendContent(R"rawliteral(</div>
      <div style="font-size:9px;color:rgba(185,28,28,0.5);text-transform:uppercase;font-weight:700;letter-spacing:1.5px;line-height:1.4;" id="ovGreeting">Good Evening</div>
    </div>
    <div style="font-size:9px;border-radius:20px;padding:3px 10px;font-weight:700;background:#16a34a;color:#fff;" id="ovTempStatus">Normal</div>
  </div>
  <div style="padding:11px 12px;">
    <div style="display:flex;align-items:flex-end;gap:6px;margin-bottom:8px;">
      <div style="font-size:64px;font-weight:900;color:#1c0a0a;letter-spacing:-5px;line-height:0.95;" id="ovTemp">--</div>
      <div style="padding-bottom:6px;">
        <div style="font-size:18px;color:rgba(185,28,28,0.35);font-weight:700;line-height:1;">&#xb0;F</div>
        <div style="font-size:7px;color:rgba(185,28,28,0.45);margin-top:3px;" id="ovFeelDew"></div>
      </div>
    </div>
    <div style="margin-bottom:9px;">
      <div style="display:flex;justify-content:space-between;margin-bottom:3px;">
        <span style="font-size:6px;color:rgba(185,28,28,0.45);font-weight:700;text-transform:uppercase;">Range Today</span>
        <span style="font-size:6px;color:rgba(185,28,28,0.45);font-weight:600;" id="ovRangeLabel"></span>
      </div>
      <div style="background:rgba(185,28,28,0.1);border-radius:99px;height:5px;position:relative;">
        <div style="position:absolute;left:20%;right:20%;height:5px;background:linear-gradient(90deg,#93c5fd,#b91c1c);border-radius:99px;opacity:0.6;" id="ovRangeBar"></div>
        <div style="position:absolute;left:calc(60% - 4px);top:-2.5px;width:9px;height:9px;background:#991b1b;border-radius:50%;border:2px solid #fff;" id="ovRangeDot"></div>
      </div>
    </div>
    <div style="display:grid;grid-template-columns:1fr 1fr 1fr;gap:5px;">
      <div style="border:1px solid rgba(185,28,28,0.25);border-radius:8px;padding:6px;">
        <div style="font-size:6px;color:rgba(185,28,28,0.5);font-weight:700;margin-bottom:2px;">&#8593; High</div>
        <div style="font-size:15px;font-weight:900;color:#b91c1c;line-height:1;" id="ovHigh">--</div>
      </div>
      <div style="border:0.3px solid rgba(29,78,216,0.2);border-radius:8px;padding:6px;">
        <div style="font-size:6px;color:rgba(29,78,216,0.5);font-weight:700;margin-bottom:2px;">&#8595; Low</div>
        <div style="font-size:15px;font-weight:900;color:#1d4ed8;line-height:1;" id="ovLow">--</div>
      </div>
      <div style="border:0.3px solid rgba(29,78,216,0.2);border-radius:8px;padding:6px;">
        <div style="font-size:6px;color:rgba(29,78,216,0.5);font-weight:700;margin-bottom:2px;">~ Hum</div>
        <div style="font-size:15px;font-weight:900;color:#1d4ed8;line-height:1;" id="ovHum">--</div>
      </div>
    </div>
  </div>
</div>
<div style="background:rgba(185,28,28,0.05);border:0.5px solid rgba(185,28,28,0.18);border-radius:11px;padding:9px 11px;margin-bottom:0"><div style="font-size:5.5px;font-weight:700;text-transform:uppercase;letter-spacing:0.8px;color:#b91c1c;margin-bottom:5px;display:flex;justify-content:space-between;align-items:center">STREAM AI Summary<span id="ovSumTime" style="font-size:5.5px;color:rgba(0,0,0,0.3);font-weight:400">Updating...</span></div><div id="ovSumText" style="font-size:9px;line-height:1.7;color:#1c0a0a">Reading sensors...</div><div id="ovSumTags" style="display:flex;gap:4px;flex-wrap:wrap;margin-top:6px"></div></div>

<!-- AIR QUALITY + ATMOS/RAIN -->
<div style="display:grid;grid-template-columns:1.4fr 1fr;gap:6px;">

  <!-- Air Quality -->
  <div style="background:#fff;border:1px solid rgba(21,128,61,0.25);border-radius:11px;overflow:hidden;cursor:pointer;" onclick="navTo('pollution')">
    <div style="background:rgba(21,128,61,0.07);padding:6px 9px;border-bottom:1px solid rgba(21,128,61,0.15);display:flex;justify-content:space-between;align-items:center;">
      <div>
        <div style="font-size:6px;color:#15803d;text-transform:uppercase;font-weight:700;line-height:1.4;">Air Quality</div>
        <div style="font-size:6px;color:rgba(21,128,61,0.45);font-weight:600;line-height:1.4;">Pollution</div>
      </div>
      <div style="font-size:7px;border-radius:20px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;" id="ovAQIStatus">Good</div>
    </div>
    <div style="padding:8px 9px;">
      <div style="display:flex;align-items:baseline;gap:3px;margin-bottom:2px;">
        <div style="font-size:34px;font-weight:900;color:#15803d;line-height:1;" id="ovAQI">--</div>
        <div style="font-size:8px;color:rgba(21,128,61,0.45);font-weight:700;">/ 500 AQI</div>
      </div>
      <div style="background:rgba(21,128,61,0.12);border-radius:99px;height:4px;margin-bottom:6px;">
        <div style="height:4px;background:#15803d;border-radius:99px;transition:width .5s ease;" id="ovAQIBar" style="width:8%"></div>
      </div>
      <!-- Mini bar chart -->
      <div style="margin-bottom:6px;">
        <div style="font-size:5px;color:rgba(21,128,61,0.45);font-weight:700;margin-bottom:3px;text-transform:uppercase;letter-spacing:0.5px;">AQI trend</div>
        <div style="display:flex;align-items:flex-end;gap:2px;height:24px;" id="ovAQIBars">
          <div style="flex:1;background:rgba(21,128,61,0.2);border-radius:2px 2px 0 0;height:60%;"></div>
          <div style="flex:1;background:rgba(21,128,61,0.2);border-radius:2px 2px 0 0;height:55%;"></div>
          <div style="flex:1;background:rgba(21,128,61,0.2);border-radius:2px 2px 0 0;height:70%;"></div>
          <div style="flex:1;background:rgba(21,128,61,0.2);border-radius:2px 2px 0 0;height:50%;"></div>
          <div style="flex:1;background:rgba(21,128,61,0.2);border-radius:2px 2px 0 0;height:65%;"></div>
          <div style="flex:1;background:rgba(21,128,61,0.2);border-radius:2px 2px 0 0;height:45%;"></div>
          <div style="flex:1;background:rgba(21,128,61,0.2);border-radius:2px 2px 0 0;height:58%;"></div>
          <div style="flex:1;background:#15803d;border-radius:2px 2px 0 0;height:40%;" id="ovAQIBarLast"></div>
        </div>
        <div style="border-top:0.5px solid rgba(21,128,61,0.15);"></div>
      </div>
      <div style="display:grid;grid-template-columns:1fr 1fr;gap:5px;">
        <div style="background:rgba(185,28,28,0.05);border-radius:7px;padding:5px 6px;">
          <div style="font-size:6px;color:#b91c1c;font-weight:700;margin-bottom:1px;">CO&#8322;</div>
          <div style="font-size:15px;font-weight:900;color:#dc2626;line-height:1;" id="ovCO2">--</div>
          <div style="font-size:5px;color:rgba(0,0,0,0.3);margin-bottom:2px;">ppm</div>
          <div style="font-size:6px;font-weight:700;" id="ovCO2Status"></div>
        </div>
        <div style="background:rgba(146,64,14,0.05);border-radius:7px;padding:5px 6px;">
          <div style="font-size:6px;color:#92400e;font-weight:700;margin-bottom:1px;">Dust</div>
          <div style="font-size:15px;font-weight:900;color:#78350f;line-height:1;" id="ovDust">--</div>
          <div style="font-size:5px;color:rgba(0,0,0,0.3);margin-bottom:2px;">&#956;g/m&#179;</div>
          <div style="font-size:6px;font-weight:700;" id="ovDustStatus"></div>
        </div>
      </div>
    </div>
  </div>

  <!-- Atmos + Rain -->
  <div style="display:flex;flex-direction:column;gap:6px;">
    <div style="background:#fff;border:1px solid rgba(109,40,217,0.25);border-radius:11px;overflow:hidden;flex:1;cursor:pointer;" onclick="navTo('atmos')">
      <div style="background:rgba(109,40,217,0.07);padding:5px 7px;border-bottom:1px solid rgba(109,40,217,0.12);">
        <div style="font-size:6px;color:#7c3aed;text-transform:uppercase;font-weight:700;line-height:1.4;">Atmosphere</div>
        <div style="font-size:6px;color:rgba(109,40,217,0.4);font-weight:600;line-height:1.4;">Pressure</div>
      </div>
      <div style="padding:6px 7px;">
        <div style="font-size:19px;font-weight:900;color:#7c3aed;line-height:1;" id="ovPres">--</div>
        <div style="font-size:6px;color:#7c3aed;font-weight:700;margin-bottom:1px;" id="ovPressTrend">-- inHg<></div>
        <div style="font-size:6px;color:rgba(0,0,0,0.3);margin-bottom:3px;" id="ovWind">-- mph wind<></div>
        <svg width="100%" height="16" viewBox="0 0 60 16" preserveAspectRatio="none" id="ovPressSpark">
          <polyline points="0,13 10,11 20,12 30,9 40,10 50,8 60,7" fill="none" stroke="#7c3aed" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" opacity="0.5"/>
        </svg>
      </div>
    </div>
    <div style="background:#fff;border:1px solid rgba(37,99,235,0.25);border-radius:11px;overflow:hidden;flex:1;cursor:pointer;" onclick="navTo('precip')">
      <div style="background:rgba(37,99,235,0.07);padding:5px 7px;border-bottom:1px solid rgba(37,99,235,0.12);">
        <div style="font-size:6px;color:#2563eb;text-transform:uppercase;font-weight:700;line-height:1.4;">Rain</div>
        <div style="font-size:6px;color:rgba(37,99,235,0.4);font-weight:600;line-height:1.4;">Precipitation</div>
      </div>
      <div style="padding:6px 7px;">
        <div style="font-size:19px;font-weight:900;color:#2563eb;line-height:1;" id="ovRain">--</div>
        <div style="font-size:6px;font-weight:700;margin-bottom:1px;" id="ovLightning"></div>
        <div style="font-size:6px;color:rgba(0,0,0,0.3);margin-bottom:3px;" id="ovRainStatus"></div>
        <svg width="100%" height="16" viewBox="0 0 60 16" preserveAspectRatio="none" id="ovRainSpark">
          <polyline points="0,14 10,14 20,13 30,14 40,14 50,14 60,13" fill="none" stroke="#2563eb" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" opacity="0.5"/>
        </svg>
      </div>
    </div>
  </div>
</div>

<!-- EARTH + HAZARDS -->
<div style="display:grid;grid-template-columns:1fr 1fr;gap:6px;">
  <div style="background:#fff;border:1px solid rgba(13,148,136,0.25);border-radius:11px;overflow:hidden;cursor:pointer;" onclick="navTo('ground')">
    <div style="background:rgba(13,148,136,0.07);padding:5px 8px;border-bottom:1px solid rgba(13,148,136,0.12);">
      <div style="font-size:6px;color:#0d9488;text-transform:uppercase;font-weight:700;line-height:1.4;">Earth</div>
      <div style="font-size:6px;color:rgba(13,148,136,0.4);font-weight:600;line-height:1.4;">Soil &amp; Water</div>
    </div>
    <div style="padding:7px 8px;">
      <div style="font-size:22px;font-weight:900;color:#0d9488;line-height:1.1;" id="ovSoil">--</div>
      <div style="background:rgba(13,148,136,0.12);border-radius:99px;height:3px;margin:3px 0 2px;">
        <div style="height:3px;background:#0d9488;border-radius:99px;transition:width .5s;" id="ovSoilBar" style="width:0%"></div>
      </div>
      <div style="font-size:6px;font-weight:700;margin-bottom:5px;" id="ovSoilStatus"></div>
      <div style="height:0.5px;background:rgba(13,148,136,0.15);margin-bottom:5px;"></div>
      <div style="font-size:15px;font-weight:900;color:#0f766e;line-height:1;" id="ovTDS">--</div>
      <div style="font-size:6px;font-weight:700;margin-top:1px;" id="ovTDSStatus"></div>
      <div style="height:0.5px;background:rgba(13,148,136,0.15);margin:5px 0"></div>
      <div id="ovEarthAction" style="font-size:6.5px;color:rgba(0,0,0,0.5);line-height:1.6">—</div>
    </div>
  </div>
  <div style="background:#fff;border:1px solid rgba(234,88,12,0.25);border-radius:11px;overflow:hidden;cursor:pointer;" onclick="navTo('hazards')">
    <div style="background:rgba(234,88,12,0.07);padding:5px 8px;border-bottom:1px solid rgba(234,88,12,0.12);">
      <div style="font-size:6px;color:#ea580c;text-transform:uppercase;font-weight:700;line-height:1.4;">Hazards</div>
      <div style="font-size:6px;color:rgba(234,88,12,0.4);font-weight:600;line-height:1.4;">UV &amp; Sound</div>
    </div>
    <div style="padding:7px 8px;">
      <div style="font-size:22px;font-weight:900;color:#ea580c;line-height:1.1;" id="ovUV">--</div>
      <div style="background:rgba(234,88,12,0.12);border-radius:99px;height:3px;margin:3px 0 2px;">
        <div style="height:3px;background:#ea580c;border-radius:99px;transition:width .5s;" id="ovUVBar" style="width:0%"></div>
      </div>
      <div style="font-size:6px;font-weight:700;margin-bottom:5px;" id="ovUVStatus"></div>
      <div style="height:0.5px;background:rgba(234,88,12,0.15);margin-bottom:5px;"></div>
      <div style="font-size:15px;font-weight:900;color:#c2410c;line-height:1;" id="ovSound">--</div>
      <div style="font-size:6px;font-weight:700;margin-top:1px;" id="ovSoundStatus"></div>
      <div style="height:0.5px;background:rgba(234,88,12,0.15);margin:5px 0"></div>
      <div id="ovHazAction" style="font-size:6.5px;color:rgba(0,0,0,0.5);line-height:1.6">—</div>
    </div>
  </div>
</div>


<div id="aiFab" onclick="openChat()" style="display:none;position:fixed;bottom:56px;right:14px;z-index:110;background:#b91c1c;border-radius:99px;padding:6px 12px 6px 10px;align-items:center;gap:5px;box-shadow:0 3px 12px rgba(185,28,28,0.4);cursor:pointer"><svg width="13" height="13" viewBox="0 0 24 24" fill="none"><path d="M21 15a2 2 0 01-2 2H7l-4 4V5a2 2 0 012-2h14a2 2 0 012 2z" fill="white"/><circle cx="8" cy="10" r="1.2" fill="rgba(255,255,255,0.7)"/><circle cx="12" cy="10" r="1.2" fill="rgba(255,255,255,0.7)"/><circle cx="16" cy="10" r="1.2" fill="rgba(255,255,255,0.7)"/></svg><span style="font-size:9px;font-weight:700;color:#fff;letter-spacing:0.1px">Ask AI</span></div>


<!-- FOOTER -->

</div>

</div>
</div>)rawliteral");

  server.sendContent(R"rawliteral(<div class="page" id="cat-weather"><div class="sensor-card col-crimson"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;"><div><div>Temperature</div></div><span id="sTempStatus" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Normal</span></div><div class="big" id="hTemp">--<span class="big-unit"> °F<span id="sTempFeelDew" style="font-size:9px;font-weight:400;margin-left:4px;opacity:0.6;"></span></span></div><div id="ncTemp"></div><div style="margin-top:8px;margin-bottom:6px;"><div style="display:flex;gap:1px;height:5px;border-radius:3px;overflow:hidden;margin-bottom:3px;"><div style="flex:1;background:#3b82f6;"></div><div style="flex:1;background:#60a5fa;"></div><div style="flex:2;background:#16a34a;"></div><div style="flex:2;background:#d97706;"></div><div style="flex:1;background:#ea580c;"></div><div style="flex:1;background:#dc2626;"></div></div><div style="display:flex;justify-content:space-between;"><span style="font-size:6px;opacity:0.45;">Cold</span><span style="font-size:6px;font-weight:700;" id="sTempZone">&#9679; Normal 64&#x2013;75&#xb0;F</span><span style="font-size:6px;opacity:0.45;">Danger</span></div></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Dew Point</div><div class="sum-val" id="sDewPoint">--</div><div class="sum-sub" id="sDewStatus">--</div></div><div class="sum-card"><div class="sum-lbl">Heat index</div><div class="sum-val" id="sTempFeel">--</div><div class="sum-sub">feels like</div></div><div class="sum-card"><div class="sum-lbl">Session min</div><div class="sum-val" id="sTempMin">--</div><div class="sum-sub">degrees F</div></div><div class="sum-card"><div class="sum-lbl">Session max</div><div class="sum-val" id="sTempMax">--</div><div class="sum-sub">degrees F</div></div></div><div class="graph-title">Temperature &mdash; degrees F</div><div class="graph-box"><canvas id="gcTemp"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#dc2626"></div><div class="graph-legend-name">Temperature over time (F)</div></div><div class="graph-ref"><div class="graph-ref-key">Normal</div><div class="graph-ref-val">64 - 75 F</div><div class="graph-ref-key">Warm</div><div class="graph-ref-val">75 - 95 F</div><div class="graph-ref-key">Critical</div><div class="graph-ref-val">Above 95 F</div></div></div></div><div class="sensor-card col-crimson"><div class="card-hdr">Sensor readings</div><div class="r-row"><div class="r-name">Temperature</div><div class="r-track"><div class="r-fill" id="rb-Temp" style="background:#dc2626;width:0%"></div></div><div class="r-val" id="rv-Temp">--</div></div><div class="r-row"><div class="r-name">Humidity</div><div class="r-track"><div class="r-fill" id="rb-Hum" style="background:#60a5fa;width:0%"></div></div><div class="r-val" id="rv-Hum">--</div></div><div style="display:flex;gap:5px;margin-top:6px;"><div style="flex:1;background:rgba(22,163,74,0.1);border-radius:5px;padding:4px 6px;font-size:8px;font-weight:600;color:#15803d;" id="sTempRangeLabel">Temp: Normal range</div><div style="flex:1;background:rgba(22,163,74,0.1);border-radius:5px;padding:4px 6px;font-size:8px;font-weight:600;color:#15803d;" id="sHumRangeLabel">Hum: Optimal</div></div></div></div><div class="page" id="cat-precip"><div class="sensor-card col-blue"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Humidity<span id="sHumStatus" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Optimal</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hHum">--<span class="big-unit"> %</span></div><div class="big-label" id="sHumFeelDew">feels dry &middot; dew --&deg;F</div><div id="ncHum"></div><div style="margin-top:10px;margin-bottom:6px;"><div style="display:flex;gap:1px;height:4px;border-radius:3px;overflow:hidden;margin-bottom:3px;"><div style="flex:1;background:#dc2626;"></div><div style="flex:1;background:#d97706;"></div><div style="flex:3;background:#16a34a;"></div><div style="flex:1;background:#d97706;"></div><div style="flex:1;background:#dc2626;"></div></div><div style="display:flex;justify-content:space-between;"><span style="font-size:6px;font-weight:700;opacity:0.4;">Dry</span><span style="font-size:6px;font-weight:700;" id="sHumZone">&#9679; Optimal 40&ndash;60%</span><span style="font-size:6px;font-weight:700;opacity:0.4;">Muggy</span></div></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Humidity</div><div class="sum-val" id="sHumNow">--</div><div class="sum-sub">percent</div></div><div class="sum-card"><div class="sum-lbl">Abs Humid</div><div class="sum-val" id="sAbsHum">--</div><div class="sum-sub">g/m&sup3;</div></div><div class="sum-card"><div class="sum-lbl">Session min</div><div class="sum-val" id="sHumMin">--</div><div class="sum-sub">percent</div></div><div class="sum-card"><div class="sum-lbl">Session max</div><div class="sum-val" id="sHumMax">--</div><div class="sum-sub">percent</div></div></div><div class="graph-title">Humidity &mdash; percent</div><div class="graph-box"><canvas id="gcHum"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#60a5fa"></div><div class="graph-legend-name">Relative humidity over time (%)</div></div><div class="graph-ref"><div class="graph-ref-key">Comfortable</div><div class="graph-ref-val">30 - 50%</div><div class="graph-ref-key">Dry</div><div class="graph-ref-val">Below 30%</div><div class="graph-ref-key">Muggy / mould risk</div><div class="graph-ref-val">Above 70%</div></div></div></div><div class="sensor-card col-blue"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Rain<span id="sRainStatus" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Dry</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hRainPct">--<span class="big-unit"> %</span></div><div class="big-label" id="sRainSubtitle">surface dry &middot; no precipitation</div><div style="margin-top:10px;margin-bottom:6px;"><div style="display:flex;gap:1px;height:4px;border-radius:3px;overflow:hidden;margin-bottom:3px;"><div style="flex:4;background:#dbeafe;"></div><div style="flex:2;background:#93c5fd;"></div><div style="flex:2;background:#3b82f6;"></div><div style="flex:1;background:#1d4ed8;"></div><div style="flex:1;background:#1e3a8a;"></div></div><div style="display:flex;justify-content:space-between;"><span style="font-size:6px;font-weight:700;" id="sRainZone">&#9679; Dry</span><span style="font-size:6px;font-weight:700;opacity:0.4;">Light</span><span style="font-size:6px;font-weight:700;opacity:0.4;">Heavy</span></div></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Status</div><div class="sum-val" id="hRainStatus">--</div><div class="sum-sub">condition</div></div><div class="sum-card"><div class="sum-lbl">Raw value</div><div class="sum-val" id="hRainRaw">--</div><div class="sum-sub">0 to 4095</div></div></div><div class="graph-title">Rain level &mdash; percent wet</div><div class="graph-box"><canvas id="gcRain"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#60a5fa"></div><div class="graph-legend-name">Rain level over time (%)</div></div><div class="graph-ref"><div class="graph-ref-key">Dry</div><div class="graph-ref-val">0%</div><div class="graph-ref-key">Active rain</div><div class="graph-ref-val">Above 20%</div><div class="graph-ref-key">Submerged</div><div class="graph-ref-val">100%</div></div></div></div><div class="sensor-card col-purple"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Lightning<span id="sLightningStatus" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Clear</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;color:#7c3aed;" id="hLightning">--<span class="big-unit" style="color:rgba(109,40,217,0.35);"> mi</span></div><div class="big-label" id="sLightningSubtitle">no strike detected</div><div id="ncLightning"></div><div class="sum-grid" style="margin-top:10px;"><div class="sum-card" style="background:rgba(109,40,217,0.07);border-color:rgba(109,40,217,.25);"><div class="sum-lbl">Last Strike</div><div class="sum-val" id="sLightningLast" style="color:#7c3aed;">None</div><div class="sum-sub">this session</div></div><div class="sum-card"><div class="sum-lbl">Detection</div><div class="sum-val" id="sLightningDetect" style="color:#16a34a;">Active</div><div class="sum-sub">scanning</div></div></div><div style="height:0.5px;background:rgba(0,0,0,0.07);margin:7px 0;"></div><div class="explain"><div class="explain-row"><span class="explain-key">Immediate danger</span><span class="explain-val">Under 3 mi</span></div><div class="explain-row"><span class="explain-key">Caution zone</span><span class="explain-val">3 - 9 mi</span></div><div class="explain-row"><span class="explain-key">Noise filtering</span><span class="explain-val">AS3935 built-in</span></div></div></div></div><div class="page" id="cat-atmos"><div class="sensor-card col-purple"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Pressure<span id="sPresStatus" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Stable</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hPres">--<span class="big-unit" style="color:rgba(109,40,217,0.35);"> inHg</span></div><div class="big-label" id="sPresSubtitle">rising &middot; stable</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:2;background:#1e3a8a"></div><div style="flex:2;background:#2563eb"></div><div style="flex:4;background:#16a34a"></div><div style="flex:2;background:#d97706"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Storm</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Changing</span><span style="font-size:6px;font-weight:700;color:#16a34a" id="zb_pres">● Stable</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">High</span></div></div><div id="ncPres"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Pressure</div><div class="sum-val" id="sPresNow">--</div><div class="sum-sub">inHg</div></div><div class="sum-card"><div class="sum-lbl">Forecast</div><div class="sum-val" id="sPresCond">--</div><div class="sum-sub">condition</div></div><div class="sum-card"><div class="sum-lbl">Session Min</div><div class="sum-val" id="sPresMin">--</div><div class="sum-sub">inHg</div></div><div class="sum-card"><div class="sum-lbl">Session Max</div><div class="sum-val" id="sPresMax">--</div><div class="sum-sub">inHg</div></div></div><div class="graph-title">Pressure &mdash; inHg</div><div class="graph-box"><canvas id="gcPres"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#c084fc"></div><div class="graph-legend-name">Atmospheric pressure (inHg)</div></div><div class="graph-ref"><div class="graph-ref-key">Clear</div><div class="graph-ref-val">30.12+ inHg</div><div class="graph-ref-key">Stable</div><div class="graph-ref-val">29.53 - 30.12</div><div class="graph-ref-key">Storm likely</div><div class="graph-ref-val">Below 29.53</div></div></div></div><div class="sensor-card col-purple"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Wind Speed<span id="sWindStatus" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Calm</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hWind">--<span class="big-unit" style="color:rgba(109,40,217,0.35);"> mph</span></div><div class="big-label" id="sWindSubtitle">Beaufort -- &middot; calm</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:3;background:#16a34a"></div><div style="flex:3;background:#d97706"></div><div style="flex:2;background:#ea580c"></div><div style="flex:2;background:#dc2626"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:#16a34a" id="zb_wind">● Calm</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Moderate</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Strong</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Gale</span></div></div><div id="ncWind"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Speed</div><div class="sum-val" id="sWindNow">--</div><div class="sum-sub">mph</div></div><div class="sum-card"><div class="sum-lbl">Beaufort</div><div class="sum-val" id="sWindBft">--</div><div class="sum-sub">scale</div></div><div class="sum-card"><div class="sum-lbl">Session Min</div><div class="sum-val" id="sWindMin">--</div><div class="sum-sub">mph</div></div><div class="sum-card"><div class="sum-lbl">Session Max</div><div class="sum-val" id="sWindMax">--</div><div class="sum-sub">mph</div></div></div><div class="graph-title">Wind Speed &mdash; mph</div><div class="graph-box"><canvas id="gcWind"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#c084fc"></div><div class="graph-legend-name">Wind speed over time (mph)</div></div><div class="graph-ref"><div class="graph-ref-key">Calm</div><div class="graph-ref-val">0 - 7 mph</div><div class="graph-ref-key">Moderate</div><div class="graph-ref-val">7 - 18 mph</div><div class="graph-ref-key">Strong / Gale</div><div class="graph-ref-val">Above 18 mph</div></div></div></div></div><div class="page" id="cat-pollution"><div class="sensor-card col-red"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Air Quality (AQI)<span id="sAQIStatus" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Good</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hAQI">--<span class="big-unit" style="color:rgba(220,38,38,0.35);"> AQI</span></div><div class="big-label" id="sAQISubtitle">good &middot; 42 of 500</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:2;background:#16a34a"></div><div style="flex:2;background:#d97706"></div><div style="flex:2;background:#ea580c"></div><div style="flex:2;background:#dc2626"></div><div style="flex:2;background:#7c3aed"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:#16a34a" id="zb_aqi">● Good</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Moderate</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Unhealthy</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Hazardous</span></div></div><div id="ncAQI"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">AQI</div><div class="sum-val" id="sAQINow">--</div><div class="sum-sub">index</div></div><div class="sum-card"><div class="sum-lbl">Rating</div><div class="sum-val" id="sAQIRate">--</div><div class="sum-sub">health level</div></div><div class="sum-card"><div class="sum-lbl">Session Min</div><div class="sum-val" id="sAQIMin">--</div><div class="sum-sub">AQI</div></div><div class="sum-card"><div class="sum-lbl">Session Max</div><div class="sum-val" id="sAQIMax">--</div><div class="sum-sub">AQI</div></div></div><div class="graph-title">Air Quality Index &mdash; 0 to 500</div><div class="graph-box"><canvas id="gcAQI"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#f87171"></div><div class="graph-legend-name">Air Quality Index (AQI)</div></div><div class="graph-ref"><div class="graph-ref-key">Good</div><div class="graph-ref-val">0 - 50</div><div class="graph-ref-key">Moderate</div><div class="graph-ref-val">51 - 100</div><div class="graph-ref-key">Unhealthy</div><div class="graph-ref-val">Above 150</div></div></div></div><div class="sensor-card col-red"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">CO2 Level<span id="sCO2Badge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Normal</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hCO2">--<span class="big-unit" style="color:rgba(220,38,38,0.35);"> ppm</span></div><div class="big-label" id="sCO2Subtitle">normal &middot; below threshold</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:2;background:#16a34a"></div><div style="flex:2;background:#d97706"></div><div style="flex:2;background:#ea580c"></div><div style="flex:2;background:#dc2626"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:#16a34a" id="zb_co2">● Fresh</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Normal</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Elevated</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Danger</span></div></div><div id="ncCO2"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">CO2</div><div class="sum-val" id="sCO2Now">--</div><div class="sum-sub">ppm</div></div><div class="sum-card"><div class="sum-lbl">Status</div><div class="sum-val" id="sCO2Status">--</div><div class="sum-sub">air quality</div></div></div><div class="graph-title">CO2 &mdash; parts per million</div><div class="graph-box"><canvas id="gcCO2"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#f87171"></div><div class="graph-legend-name">CO2 concentration (ppm)</div></div><div class="graph-ref"><div class="graph-ref-key">Fresh air</div><div class="graph-ref-val">400 ppm</div><div class="graph-ref-key">Normal indoors</div><div class="graph-ref-val">400 - 800</div><div class="graph-ref-key">Ventilate now</div><div class="graph-ref-val">Above 1000</div></div></div></div><div class="sensor-card col-red"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Dust / Particulates<span id="sDustBadge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Clean</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hDust">--<span class="big-unit" style="color:rgba(220,38,38,0.35);"> μg/m³</span></div><div class="big-label" id="sDustSubtitle">clean &middot; below safe limit</div><div id="ncDust"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">PM2.5</div><div class="sum-val" id="sDustNow">--</div><div class="sum-sub">μg/m³</div></div><div class="sum-card"><div class="sum-lbl">Rating</div><div class="sum-val" id="sDustRating">--</div><div class="sum-sub">air quality</div></div></div><div class="graph-title">Dust &mdash; micrograms per cubic metre</div><div class="graph-box"><canvas id="gcDust"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#f87171"></div><div class="graph-legend-name">Dust / particulate matter (μg/m³)</div></div><div class="graph-ref"><div class="graph-ref-key">Good</div><div class="graph-ref-val">Below 35</div><div class="graph-ref-key">Moderate</div><div class="graph-ref-val">35 - 75</div><div class="graph-ref-key">Unhealthy</div><div class="graph-ref-val">Above 75</div></div></div></div></div>)rawliteral");
  server.sendContent(R"rawliteral(<div class="page" id="cat-ground"><div class="sensor-card col-teal"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Water Quality (TDS)<span id="sTDSStatusBadge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Excellent</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hTDS">--<span class="big-unit" style="color:rgba(13,148,136,0.35);"> ppm</span></div><div class="big-label" id="sTDSSubtitle">-- &middot; --</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:3;background:#16a34a"></div><div style="flex:3;background:#d97706"></div><div style="flex:2;background:#dc2626"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:#16a34a" id="zb_tds">● Excellent</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Good</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Poor</span></div></div><div id="ncTDS"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">TDS</div><div class="sum-val" id="sTDSNow">--</div><div class="sum-sub">ppm</div></div><div class="sum-card"><div class="sum-lbl">Quality</div><div class="sum-val" id="sTDSQual">--</div><div class="sum-sub">rating</div></div><div class="sum-card"><div class="sum-lbl">Conductivity</div><div class="sum-val" id="sTDSCond">--</div><div class="sum-sub">&mu;S/cm</div></div><div class="sum-card"><div class="sum-lbl">Use For</div><div class="sum-val" id="sTDSUse">--</div><div class="sum-sub">safe</div></div></div><div class="graph-title">Water Quality &mdash; TDS (ppm)</div><div class="graph-box"><canvas id="gcTDS"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#2dd4bf"></div><div class="graph-legend-name">Water quality TDS (ppm)</div></div><div class="graph-ref"><div class="graph-ref-key">Excellent</div><div class="graph-ref-val">0 - 300 ppm</div><div class="graph-ref-key">Good</div><div class="graph-ref-val">300 - 600 ppm</div><div class="graph-ref-key">Poor</div><div class="graph-ref-val">Above 600 ppm</div></div></div></div><div class="sensor-card col-teal"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Soil Moisture<span id="sSoilStatusBadge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Optimal</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hSoil">--<span class="big-unit" style="color:rgba(13,148,136,0.35);"> %</span></div><div class="big-label" id="sSoilSubtitle">-- &middot; --</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:2;background:#d97706"></div><div style="flex:4;background:#16a34a"></div><div style="flex:2;background:#2563eb"></div><div style="flex:2;background:#1e3a8a"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Dry</span><span style="font-size:6px;font-weight:700;color:#16a34a" id="zb_soil">● Optimal</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Moist</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Wet</span></div></div><div id="ncSoil"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Moisture</div><div class="sum-val" id="sSoilNow">--</div><div class="sum-sub">percent</div></div><div class="sum-card"><div class="sum-lbl">Status</div><div class="sum-val" id="sSoilStatus">--</div><div class="sum-sub">condition</div></div><div class="sum-card"><div class="sum-lbl">Irrigation</div><div class="sum-val" id="sSoilIrr">--</div><div class="sum-sub">advisory</div></div><div class="sum-card"><div class="sum-lbl">Dry Below</div><div class="sum-val" id="sSoilThresh">25%</div><div class="sum-sub">threshold</div></div></div><div class="graph-title">Soil Moisture &mdash; percent</div><div class="graph-box"><canvas id="gcSoil"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#2dd4bf"></div><div class="graph-legend-name">Soil moisture over time (%)</div></div><div class="graph-ref"><div class="graph-ref-key">Dry</div><div class="graph-ref-val">Below 25%</div><div class="graph-ref-key">Optimal</div><div class="graph-ref-val">25 - 60%</div><div class="graph-ref-key">Waterlogged</div><div class="graph-ref-val">Above 80%</div></div></div></div></div><div class="page" id="cat-hazards"><div class="sensor-card col-orange"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Vibration<span id="sVibBadge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">None</span></div><div class="big" id="hVib" style="font-size:40px;color:#16a34a;">None</div><div class="big-label" id="sVibSubtitle">no vibration detected</div><div id="ncVib"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Status</div><div class="sum-val" id="sVibStatus">--</div><div class="sum-sub">detection</div></div><div class="sum-card"><div class="sum-lbl">Sensitivity</div><div class="sum-val" style="color:#c2410c;">High</div><div class="sum-sub">sw-420</div></div></div><div class="explain"><div class="explain-row"><span class="explain-key">Detection type</span><span class="explain-val">Physical shock or movement</span></div><div class="explain-row"><span class="explain-key">Use cases</span><span class="explain-val">Earthquakes, machinery, security</span></div></div></div><div class="sensor-card col-orange"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Sound Level<span id="sSoundBadge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#16a34a;color:#fff;">Quiet</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hSound">--<span class="big-unit" style="color:rgba(194,65,12,0.35);"> dB</span></div><div class="big-label" id="sSoundSubtitle">quiet &middot; below safe limit</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:3;background:#16a34a"></div><div style="flex:3;background:#d97706"></div><div style="flex:2;background:#dc2626"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:#16a34a" id="zb_sound">● Quiet</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Moderate</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Harmful</span></div></div><div id="ncSound"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Sound</div><div class="sum-val" id="sSoundNow">--</div><div class="sum-sub">dB</div></div><div class="sum-card"><div class="sum-lbl">Level</div><div class="sum-val" id="sSoundLevel">--</div><div class="sum-sub">condition</div></div></div><div class="graph-title">Sound Level &mdash; dB</div><div class="graph-box"><canvas id="gcSound"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#fb923c"></div><div class="graph-legend-name">Sound level over time (dB)</div></div><div class="graph-ref"><div class="graph-ref-key">Quiet</div><div class="graph-ref-val">Below 60 dB</div><div class="graph-ref-key">Moderate</div><div class="graph-ref-val">60 - 85 dB</div><div class="graph-ref-key">Harmful</div><div class="graph-ref-val">Above 85 dB</div></div></div></div><div class="sensor-card col-orange"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">Light Level<span id="sLightBadge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#d97706;color:#fff;">Moderate</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hLight">--<span class="big-unit" style="color:rgba(194,65,12,0.35);"> lux</span></div><div class="big-label" id="sLightSubtitle">moderate &middot; indoor light</div><div id="ncLight"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">Light</div><div class="sum-val" id="sLightNow">--</div><div class="sum-sub">lux</div></div><div class="sum-card"><div class="sum-lbl">Condition</div><div class="sum-val" id="sLightCond">--</div><div class="sum-sub">level</div></div></div><div class="graph-title">Light Level &mdash; lux</div><div class="graph-box"><canvas id="gcLight"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#fb923c"></div><div class="graph-legend-name">Ambient light level (lux)</div></div><div class="graph-ref"><div class="graph-ref-key">Dark / moonlight</div><div class="graph-ref-val">1 - 10 lux</div><div class="graph-ref-key">Office lighting</div><div class="graph-ref-val">100 - 500</div><div class="graph-ref-key">Bright / sunlight</div><div class="graph-ref-val">1000+</div></div></div></div><div class="sensor-card col-orange"><div class="card-hdr" style="display:flex;justify-content:space-between;align-items:center;">UV Index<span id="sUVBadge" style="font-size:7px;border-radius:99px;padding:2px 8px;font-weight:700;background:#d97706;color:#fff;">Moderate</span></div><div class="big" style="display:flex;align-items:flex-end;gap:4px;" id="hUV">--<span class="big-unit" style="color:rgba(194,65,12,0.35);"> UV</span></div><div class="big-label" id="sUVSubtitle">moderate &middot; spf 30+ recommended</div><div style="margin:8px 0 2px"><div style="display:flex;height:4px;border-radius:3px;overflow:hidden;gap:1px;margin-bottom:3px"><div style="flex:2;background:#16a34a"></div><div style="flex:2;background:#d97706"></div><div style="flex:2;background:#ea580c"></div><div style="flex:2;background:#dc2626"></div><div style="flex:1;background:#7c3aed"></div></div><div style="display:flex;justify-content:space-between"><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Low</span><span style="font-size:6px;font-weight:700;color:#d97706" id="zb_uv">● Moderate</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">High</span><span style="font-size:6px;font-weight:700;color:rgba(0,0,0,0.35)">Extreme</span></div></div><div id="ncUV"></div><div class="sum-grid"><div class="sum-card hi"><div class="sum-lbl">UV Index</div><div class="sum-val" id="sUVNow">--</div><div class="sum-sub">index</div></div><div class="sum-card"><div class="sum-lbl">Risk</div><div class="sum-val" id="sUVRisk">--</div><div class="sum-sub">exposure level</div></div><div class="sum-card"><div class="sum-lbl">Min SPF</div><div class="sum-val" id="sUVSPF">--</div><div class="sum-sub">recommended</div></div><div class="sum-card"><div class="sum-lbl">Burn (fair)</div><div class="sum-val" id="sUVBurn">--</div><div class="sum-sub">min est.</div></div></div><div class="graph-title">UV Index &mdash; 0 to 11+</div><div class="graph-box"><canvas id="gcUV"></canvas></div><div class="graph-legend"><div class="graph-legend-top"><div class="graph-legend-line" style="background:#fb923c"></div><div class="graph-legend-name">UV index over time</div></div><div class="graph-ref"><div class="graph-ref-key">Low</div><div class="graph-ref-val">0 - 2</div><div class="graph-ref-key">Moderate</div><div class="graph-ref-val">3 - 5</div><div class="graph-ref-key">High / Extreme</div><div class="graph-ref-val">6+</div></div></div></div></div>)rawliteral");
  server.sendContent(R"rawliteral(
<div id="aiBackdrop" onclick="closeChat()" style="display:none;position:fixed;inset:0;z-index:199;background:rgba(0,0,0,0.6);backdrop-filter:blur(4px);-webkit-backdrop-filter:blur(4px)"></div>
<div id="aiOverlay" style="display:none;position:fixed;bottom:0;left:0;right:0;z-index:200;background:#ffffff;border-radius:22px 22px 0 0;height:78vh;flex-direction:column;box-shadow:0 -8px 40px rgba(0,0,0,0.18)"><div style="padding:12px 0 0;flex-shrink:0;display:flex;justify-content:center"><div style="width:36px;height:4px;background:rgba(0,0,0,0.1);border-radius:99px"></div></div><div style="display:flex;align-items:center;justify-content:space-between;padding:14px 18px 0;flex-shrink:0"><div style="display:flex;align-items:center;gap:10px"><div style="width:36px;height:36px;border-radius:10px;background:#b91c1c;display:flex;align-items:center;justify-content:center;flex-shrink:0"><svg width="18" height="18" viewBox="0 0 24 24" fill="none"><path d="M12 2C6.48 2 2 6.48 2 12s4.48 10 10 10 10-4.48 10-10S17.52 2 12 2zm-1 14H9V8h2v8zm4 0h-2V8h2v8z" fill="white" opacity="0.3"/><path d="M21 15a2 2 0 01-2 2H7l-4 4V5a2 2 0 012-2h14a2 2 0 012 2z" fill="white"/></svg></div><div><div style="font-size:15px;font-weight:800;color:#0f0606;letter-spacing:-0.4px;line-height:1.1">Ask STREAM AI</div><div style="font-size:9px;color:rgba(0,0,0,0.35);font-weight:500;letter-spacing:0.2px;margin-top:1px">Powered by Claude · Live sensor data</div></div></div><div onclick="closeChat()" style="width:30px;height:30px;border-radius:50%;background:rgba(0,0,0,0.06);display:flex;align-items:center;justify-content:center;cursor:pointer;border:0.5px solid rgba(0,0,0,0.08)"><svg width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="rgba(0,0,0,0.4)" stroke-width="2.5" stroke-linecap="round"><path d="M18 6L6 18M6 6l12 12"/></svg></div></div><div style="height:0.5px;background:rgba(0,0,0,0.07);margin:12px 18px 0;flex-shrink:0"></div><div id="aiCtxTags" style="display:flex;gap:6px;flex-wrap:nowrap;overflow-x:auto;padding:10px 18px 0;flex-shrink:0;scrollbar-width:none;-webkit-overflow-scrolling:touch"></div><div id="aiMessages" style="flex:1;overflow-y:auto;padding:10px 18px;display:flex;flex-direction:column;gap:8px;min-height:0;scrollbar-width:none"></div><div style="flex-shrink:0;padding:10px 18px 14px"><div style="display:flex;align-items:center;gap:8px;background:#f5f5f5;border-radius:14px;padding:8px 8px 8px 14px;border:0.5px solid rgba(0,0,0,0.08)"><input id="aiInput" type="text" placeholder="Ask about conditions, trends, readings..." style="flex:1;background:transparent;border:none;outline:none;font-size:11px;color:#0f0606;font-weight:400;min-width:0" onkeydown="if(event.key==='Enter')sendChat()"/><div onclick="sendChat()" style="width:34px;height:34px;border-radius:10px;background:#b91c1c;flex-shrink:0;display:flex;align-items:center;justify-content:center;cursor:pointer;box-shadow:0 2px 8px rgba(185,28,28,0.35)"><svg width="14" height="14" viewBox="0 0 24 24" fill="none"><path d="M22 2L11 13" stroke="white" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/><path d="M22 2L15 22 11 13 2 9l20-7z" stroke="white" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/></svg></div></div><div style="font-size:8px;color:rgba(0,0,0,0.2);text-align:center;margin-top:7px;letter-spacing:0.2px">STREAM AI · Requires internet connection · Sensor data encrypted</div></div></div>
<div class="page" id="page-trends" style="display:none"><div class="pg-title" style="font-size:26px;font-weight:900;margin-bottom:2px">Trends</div><div class="pg-sub" style="font-size:10px;text-transform:uppercase;letter-spacing:1px;margin-bottom:10px">Tap any sensor to expand</div><div style="display:grid;grid-template-columns:repeat(4,1fr);gap:5px;margin-bottom:10px"><div class="gpill on" id="gp-Temp" onclick="selGraph('Temp','F',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#dc2626" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#dc2626" stroke-width="4.5" stroke-dasharray="72.0 53.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#dc2626" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">TEMP</text></svg><div id="gpv-Temp" style="font-size:11px;font-weight:900;color:#dc2626;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-Hum" onclick="selGraph('Hum','%',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#2563eb" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#2563eb" stroke-width="4.5" stroke-dasharray="55.0 70.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#2563eb" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">HUM</text></svg><div id="gpv-Hum" style="font-size:11px;font-weight:900;color:#2563eb;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-Pres" onclick="selGraph('Pres','inHg',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#7c3aed" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#7c3aed" stroke-width="4.5" stroke-dasharray="82.0 43.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#7c3aed" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">PRES</text></svg><div id="gpv-Pres" style="font-size:11px;font-weight:900;color:#7c3aed;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-Wind" onclick="selGraph('Wind','mph',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#7c3aed" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#7c3aed" stroke-width="4.5" stroke-dasharray="28.0 97.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#7c3aed" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">WIND</text></svg><div id="gpv-Wind" style="font-size:11px;font-weight:900;color:#7c3aed;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-AQI" onclick="selGraph('AQI','AQI',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#dc2626" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#dc2626" stroke-width="4.5" stroke-dasharray="18.0 107.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#dc2626" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">AQI</text></svg><div id="gpv-AQI" style="font-size:11px;font-weight:900;color:#dc2626;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-CO2" onclick="selGraph('CO2','ppm',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#dc2626" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#dc2626" stroke-width="4.5" stroke-dasharray="45.0 80.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#dc2626" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">CO₂</text></svg><div id="gpv-CO2" style="font-size:11px;font-weight:900;color:#dc2626;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-Soil" onclick="selGraph('Soil','%',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#0d9488" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#0d9488" stroke-width="4.5" stroke-dasharray="52.0 73.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#0d9488" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">SOIL</text></svg><div id="gpv-Soil" style="font-size:11px;font-weight:900;color:#0d9488;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-UV" onclick="selGraph('UV','UV',this)" style="text-align:center;cursor:pointer;padding:3px 2px;border-radius:10px;background:transparent"><svg width="52" height="52" viewBox="0 0 52 52" style="overflow:visible"><circle cx="26" cy="26" r="20" fill="none" stroke="#c2410c" stroke-opacity="0.12" stroke-width="4.5"/><circle cx="26" cy="26" r="20" fill="none" stroke="#c2410c" stroke-width="4.5" stroke-dasharray="40.0 85.6" stroke-dashoffset="31.4" stroke-linecap="round"/><text x="26" y="27" text-anchor="middle" dominant-baseline="middle" font-size="6" font-weight="700" fill="#c2410c" fill-opacity="0.7" font-family="-apple-system,BlinkMacSystemFont,sans-serif">UV</text></svg><div id="gpv-UV" style="font-size:11px;font-weight:900;color:#c2410c;line-height:1.1;margin-top:1px">--</div></div><div class="gpill" id="gp-Rain" onclick="selGraph('Rain','%',this)" style="display:none"><div id="gpv-Rain">--</div></div><div class="gpill" id="gp-Dust" onclick="selGraph('Dust','ug/m3',this)" style="display:none"><div id="gpv-Dust">--</div></div><div class="gpill" id="gp-TDS" onclick="selGraph('TDS','ppm',this)" style="display:none"><div id="gpv-TDS">--</div></div><div class="gpill" id="gp-Sound" onclick="selGraph('Sound','dB',this)" style="display:none"><div id="gpv-Sound">--</div></div><div class="gpill" id="gp-Light" onclick="selGraph('Light','lux',this)" style="display:none"><div id="gpv-Light">--</div></div></div><div style="font-size:10px;font-weight:700;color:rgba(255,255,255,.2);text-transform:uppercase;letter-spacing:1px;margin:12px 0 4px;padding-top:10px;border-top:0.5px solid rgba(255,255,255,.06)" id="gFullTitle">Temperature - degrees F</div><div class="full-graph"><canvas id="gcFull"></canvas></div><div class="gstats"><div class="gstat"><div class="gstat-lbl">Min</div><div class="gstat-val" id="gSMin">--</div></div><div class="gstat"><div class="gstat-lbl">Avg</div><div class="gstat-val" id="gSAvg">--</div></div><div class="gstat"><div class="gstat-lbl">Max</div><div class="gstat-val" id="gSMax">--</div></div><div class="gstat" id="gStatNow" style="background:#b91c1c!important;border-radius:8px;"><div class="gstat-lbl" style="color:rgba(255,255,255,0.7)!important">Now</div><div class="gstat-val" id="gSLast" style="color:#fff!important">--</div></div></div></div><div class="page" id="page-alerts" style="display:none"><div class="pg-title" style="font-size:26px;font-weight:900;margin-bottom:2px">Alerts</div><div style="display:flex;align-items:center;justify-content:space-between;margin-bottom:14px;"><div class="pg-sub" style="font-size:10px;text-transform:uppercase;letter-spacing:1px;">Live sensor warnings</div><div onclick="clearAlerts()" style="font-size:10px;color:rgba(220,38,38,0.7);background:rgba(220,38,38,0.08);border:0.5px solid rgba(220,38,38,0.25);border-radius:6px;padding:4px 10px;cursor:pointer;">Clear</div></div><div id="alertBox"><div class="no-alert">No alerts - all sensors normal</div></div></div><div class="page" id="page-log" style="display:none"><div style="display:flex;align-items:center;justify-content:space-between;margin-bottom:3px"><div class="pg-title" style="font-size:22px;font-weight:900;letter-spacing:-0.5px">Data Log</div><div id="logCount" style="font-size:7px;font-weight:700;background:rgba(185,28,28,0.1);color:#b91c1c;padding:1px 7px;border-radius:99px"></div></div><div class="pg-sub" style="font-size:8px;text-transform:uppercase;letter-spacing:1px;margin-bottom:10px">Last readings · newest first</div><div id="logTable"></div></div>
<div class="bot-nav"><div class="nav-btn on" id="nb-home" onclick="showNav('home')">Home</div><div class="nav-btn" id="nb-trends" onclick="showNav('trends')">Trends</div><div class="nav-btn" id="nb-alerts" onclick="showNav('alerts')">Alerts</div><div class="nav-btn" id="nb-log" onclick="showNav('log')">Log</div></div>)rawliteral");
  server.sendContent(R"rawliteral(<script>var D={};
var f={};
var isDark = false;
function toggleTheme(){
isDark = !isDark;
document.body.classList.toggle('dark', isDark);
document.body.classList.toggle('light', !isDark);
var btn = document.getElementById('themeBtn');
var lbl = document.getElementById('themeLabel');
var ico = document.getElementById('themeIcon');
var hdr=document.querySelector('.hdr');
if(isDark){
btn.style.cssText = 'display:flex;align-items:center;gap:4px;background:rgba(255,255,255,.07);border:0.5px solid rgba(255,255,255,.15);border-radius:99px;padding:4px 9px;font-size:8px;color:rgba(255,255,255,.5);cursor:pointer;white-space:nowrap;';
lbl.textContent = 'Light';
ico.innerHTML = '<circle cx="8" cy="8" r="4"/><path d="M8 1v2M8 13v2M1 8h2M13 8h2M3.1 3.1l1.4 1.4M11.5 11.5l1.4 1.4M3.1 12.9l1.4-1.4M11.5 4.5l1.4-1.4" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" fill="none"/>';
if(hdr) hdr.style.paddingBottom='';
} else {
btn.style.cssText = 'display:flex;align-items:center;gap:4px;background:rgba(0,0,0,.2);border:0.5px solid rgba(0,0,0,.1);border-radius:99px;padding:4px 9px;font-size:8px;color:rgba(255,255,255,0.65);cursor:pointer;white-space:nowrap;';
lbl.textContent = 'Dark';
ico.innerHTML = '<path d="M14 10A6 6 0 0 1 6 2a6 6 0 1 0 8 8z" fill="currentColor"/>';
if(hdr) hdr.style.paddingBottom='';
}
}
document.body.classList.add('light');

var curNav='home', curCat='weather', curGraph='Temp', curGraphUnit='C';
var tabColor='#dc2626';
function showNav(n){
curNav=n;
document.querySelectorAll('.nav-btn').forEach(function(b){b.classList.remove('on');});
document.getElementById('nb-'+n).classList.add('on');
document.getElementById('catTabs').style.display=(n==='home')?'flex':'none';
document.querySelectorAll('.page').forEach(function(p){p.style.display='none';});
if(n==='home') document.getElementById('cat-'+curCat).style.display='block';
else document.getElementById('page-'+n).style.display='block';
if(n==='trends') drawFull();
if(n==='log') buildLog();
if(n==='alerts') renderAlerts();
var _fab=document.getElementById('aiFab');
if(_fab) _fab.style.display=(n==='home'||n==='trends'||n==='alerts'||n==='log')?'flex':'none';
}
function showCat(c,el){
curCat=c;
var color=el.getAttribute('data-color')||'#dc2626';
tabColor=color;
document.querySelectorAll('.cat-tab').forEach(function(t){
t.classList.remove('on');
t.style.color=''; t.style.borderBottomColor='';
});
el.classList.add('on');
el.style.color=color;
el.style.borderBottomColor=color;
var lm=document.body.classList.contains('light');
document.querySelectorAll('.graph-box').forEach(function(b){
b.style.borderTopColor=color+(lm?'25':'33');
b.style.borderBottomColor=color+(lm?'25':'33');
b.style.background=lm?(color+'06'):(color+'09');
});
document.querySelectorAll('.graph-title').forEach(function(l){
l.style.color=lm?(color+'cc'):(color+'88');
});
document.querySelectorAll('.sum-card.hi').forEach(function(s){
s.style.borderColor=color+(lm?'33':'44');
s.style.background=lm?'rgba(185,28,28,0.07)':(color+'12');
});
document.querySelectorAll('.sum-card.hi .sum-val').forEach(function(v){
v.style.color=lm?'#b91c1c':color;
});
document.querySelectorAll('.page').forEach(function(p){p.style.display='none';});
document.getElementById('cat-'+c).style.display='block';
var _fab=document.getElementById('aiFab');if(_fab)_fab.style.display=(c==='all')?'flex':'none';
}
var _cats = ['all', 'weather', 'precip', 'atmos', 'pollution', 'ground', 'hazards'];
var _swipeStartX = 0;
var _swipeStartY = 0;
var _swipeEl = null;
function _getTabEl(name) {
return document.querySelector('.cat-tab[onclick*="' + name + '"]');
}
document.addEventListener('touchstart', function(e) {
if (curNav !== 'home') return;
_swipeStartX = e.touches[0].clientX;
_swipeStartY = e.touches[0].clientY;
}, {passive: true});
document.addEventListener('touchend', function(e) {
if (curNav !== 'home') return;
var dx = e.changedTouches[0].clientX - _swipeStartX;
var dy = e.changedTouches[0].clientY - _swipeStartY;
if (Math.abs(dx) < 50 || Math.abs(dy) > Math.abs(dx) * 0.7) return;
var idx = _cats.indexOf(curCat);
if (dx < 0 && idx < _cats.length - 1) {
var next = _cats[idx + 1];
var el = _getTabEl(next);
if (el) showCat(next, el);
} else if (dx > 0 && idx > 0) {
var prev = _cats[idx - 1];
var el = _getTabEl(prev);
if (el) showCat(prev, el);
}
}, {passive: true});
var gpColors={
Temp:'#dc2626',
Hum:'#60a5fa', Rain:'#60a5fa',
Pres:'#c084fc', Wind:'#c084fc',
AQI:'#f87171', CO2:'#f87171', Dust:'#f87171',
TDS:'#2dd4bf', Soil:'#2dd4bf',
Sound:'#fb923c',Light:'#fb923c',UV:'#fb923c'
};
function selGraph(key,unit,el){
curGraph=key; curGraphUnit=unit;
document.querySelectorAll('.gpill').forEach(function(p){
p.classList.remove('on');
p.style.background='';
p.style.border='';
p.style.color='';
p.style.borderColor='';
p.style.fontWeight='';
});
initPills();
var col = gpColors[key] || '#dc2626';
var r=parseInt(col.slice(1,3),16),g=parseInt(col.slice(3,5),16),b=parseInt(col.slice(5,7),16);
el.classList.add('on');
el.style.background='';
el.style.border='1.5px solid '+col;
el.style.fontWeight='';
document.getElementById('gFullTitle').textContent=el.textContent+' - '+unit;
var fg=document.querySelector('.full-graph');
if(fg){fg.style.borderTopColor=col+'33';fg.style.borderBottomColor=col+'33';fg.style.background=col+'08';}
['Min','Max','Avg'].forEach(function(s){
var e=document.getElementById('lg'+key+s); if(e) e.style.color=col;
});
drawFull();
}
function getArr(key){
var map={Temp:'hTemp',Hum:'hHum',Rain:'hRain',Pres:'hPres',Wind:'hWind',
AQI:'hAQI',CO2:'hCO2',Dust:'hDust',TDS:'hTDS',Soil:'hSoil',
Sound:'hSound',Light:'hLight',UV:'hUV'};
return D[map[key]]||[];
}
function drawGraph(canvasId,data,color,fixedMin,fixedMax){
var c=document.getElementById(canvasId);
if(!c)return;
var dpr=window.devicePixelRatio||1;
var rect=c.getBoundingClientRect();
c.width=rect.width*dpr; c.height=rect.height*dpr;
var ctx=c.getContext('2d');
ctx.scale(dpr,dpr);
var W=rect.width,H=rect.height;
var pL=42,pR=16,pT=18,pB=28;
var gW=W-pL-pR,gH=H-pT-pB;
ctx.clearRect(0,0,W,H);
var isLt=document.body.classList.contains('light');
var axC=isLt?'rgba(0,0,0,0.55)':'rgba(255,255,255,0.55)';
var grC=isLt?'rgba(0,0,0,0.07)':'rgba(255,255,255,.06)';
var axL=isLt?'rgba(0,0,0,0.2)':'rgba(255,255,255,.15)';
if(!data||data.length<2){
ctx.font='10px -apple-system,sans-serif';
ctx.fillStyle=isLt?'rgba(0,0,0,0.25)':'rgba(255,255,255,0.12)';
ctx.textAlign='center';
ctx.fillText('Waiting for data...',W/2,H/2);
return;
}
var lo=fixedMin!==undefined?fixedMin:Math.min.apply(null,data);
var hi=fixedMax!==undefined?fixedMax:Math.max.apply(null,data);
if(hi===lo){hi=lo+1;}
var n=data.length;
var slot=gW/n;
var bW=Math.max(2,slot*0.55);
function cx(i){return pL+slot*0.5+i*slot;}
function cy(v){return pT+gH-((v-lo)/(hi-lo))*gH;}
ctx.font='9px -apple-system,sans-serif';
ctx.textAlign='right';
for(var t=0;t<=4;t++){
var yv=lo+(hi-lo)*(t/4);
var yp=cy(yv);
ctx.beginPath();ctx.moveTo(pL,yp);ctx.lineTo(W-pR,yp);
ctx.strokeStyle=grC;ctx.lineWidth=0.5;ctx.stroke();
ctx.fillStyle=axC;
var lbl=Math.abs(yv)>=100?Math.round(yv).toString():yv.toFixed(1);
ctx.fillText(lbl,pL-3,yp+3);
}
ctx.textAlign='center';ctx.fillStyle=axC;
var allTimes=D.ht||[];var times=allTimes.length>n?allTimes.slice(-n):allTimes;
var lastTs=times[times.length-1]||0;
for(var i=0;i<n;i++){
var xp=cx(i);
var ts=times[i]||i*2;
var isLast=(i===n-1);
var tlbl;
if(isLast){tlbl='Live';}
else{var ageSec=lastTs-ts;var _d=new Date(new Date().getTime()-ageSec*1000);tlbl=('0'+_d.getHours()).slice(-2)+':'+('0'+_d.getMinutes()).slice(-2)+':'+('0'+_d.getSeconds()).slice(-2);}
ctx.font=isLast?'bold 8px -apple-system,sans-serif':'8px -apple-system,sans-serif';
ctx.fillStyle=isLast?color:axC;
ctx.fillText(tlbl,xp,H-pB+11);
}
ctx.beginPath();ctx.moveTo(pL,pT);ctx.lineTo(pL,H-pB);ctx.lineTo(W-pR,H-pB);
ctx.strokeStyle=axL;ctx.lineWidth=0.5;ctx.stroke();
var r=parseInt(color.slice(1,3),16)||220;
var g=parseInt(color.slice(3,5),16)||38;
var b=parseInt(color.slice(5,7),16)||38;
// Draw bars
for(var i=0;i<n;i++){
var bx=cx(i)-bW/2;
var by=cy(data[i]);
var bh=H-pB-by;
ctx.fillStyle='rgba('+r+','+g+','+b+',0.18)';
ctx.beginPath();
ctx.roundRect(bx,by,bW,bh,2);
ctx.fill();
}
// Draw area fill
var grad=ctx.createLinearGradient(0,pT,0,H-pB);
grad.addColorStop(0,'rgba('+r+','+g+','+b+',0.35)');
grad.addColorStop(1,'rgba('+r+','+g+','+b+',0.02)');
ctx.beginPath();
ctx.moveTo(cx(0),cy(data[0]));
for(var i=1;i<n;i++){
var x0=cx(i-1),y0=cy(data[i-1]),x1=cx(i),y1=cy(data[i]);
var cpx=(x0+x1)/2;
ctx.bezierCurveTo(cpx,y0,cpx,y1,x1,y1);
}
ctx.lineTo(cx(n-1),H-pB);ctx.lineTo(cx(0),H-pB);ctx.closePath();
ctx.fillStyle=grad;ctx.fill();
// Draw line
ctx.beginPath();
ctx.moveTo(cx(0),cy(data[0]));
for(var i=1;i<n;i++){
var x0=cx(i-1),y0=cy(data[i-1]),x1=cx(i),y1=cy(data[i]);
var cpx=(x0+x1)/2;
ctx.bezierCurveTo(cpx,y0,cpx,y1,x1,y1);
}
ctx.strokeStyle=color;ctx.lineWidth=2.5;ctx.lineJoin='round';ctx.stroke();
// Dot at all points
for(var i=0;i<n;i++){
var isLast=(i===n-1);
ctx.beginPath();
ctx.arc(cx(i),cy(data[i]),isLast?4:2.5,0,Math.PI*2);
ctx.fillStyle=isLast?color:'rgba('+r+','+g+','+b+',0.55)';
ctx.fill();
if(isLast){ctx.beginPath();ctx.arc(cx(i),cy(data[i]),7,0,Math.PI*2);ctx.strokeStyle='rgba('+r+','+g+','+b+',0.25)';ctx.lineWidth=2;ctx.stroke();}
}
}
function drawFull(){
var rawData=getArr(curGraph);
var data=rawData&&rawData.length>5?rawData.slice(-5):rawData;
var col=gpColors[curGraph]||'#dc2626';
drawGraph('gcFull',data,col);
if(!data||data.length===0)return;
var mn=Math.min.apply(null,data),mx=Math.max.apply(null,data);
var sm=data.reduce(function(a,b){return a+b;},0);
document.getElementById('gSMin').textContent=mn.toFixed(1);
document.getElementById('gSMax').textContent=mx.toFixed(1);
document.getElementById('gSAvg').textContent=(sm/data.length).toFixed(1);
document.getElementById('gSLast').textContent=data[data.length-1].toFixed(1);
// Update all pill values
var pillMap={Temp:[D.temp,'°F'],Hum:[D.hum,'%'],Rain:[Math.max(0,Math.min(100,Math.round(100-(D.rain||0)/40.95))),'%'],
  Pres:[(D.pres*0.02953),'inHg'],Wind:[D.wind,' mph'],AQI:[D.aqi,' AQI'],CO2:[D.co2,' ppm'],
  Dust:[D.dust,' ug'],TDS:[D.tds,' ppm'],Soil:[D.soil,'%'],Sound:[D.sound,' dB'],Light:[D.light,' lux'],UV:[D.uv,' UV']};
Object.keys(pillMap).forEach(function(k){
  var el=document.getElementById('gpv-'+k);
  if(!el) return;
  var v=pillMap[k][0],u=pillMap[k][1];
  if(v==null||v===undefined) return;
  var vf=typeof v==='number'?(Math.abs(v)>=100?Math.round(v).toString():v.toFixed(1)):v;
  el.textContent=vf+u;
});
if(D.flags){
var ncMap={Temp:'dht',Hum:'dht',Rain:'rain',Pres:'bmp',Wind:'wind',
AQI:'mq135',CO2:'co2',Dust:'dust',TDS:'tds',Soil:'soil',
Sound:'sound',Light:'light',UV:'uv'};
Object.keys(ncMap).forEach(function(k){
var el=document.getElementById('gp-'+k);
if(el){D.flags[ncMap[k]]?el.classList.remove('nc'):el.classList.add('nc');}
});
}
}
function buildLog(){
var el=document.getElementById('logTable');
var cnt=document.getElementById('logCount');
if(!D.ht||D.pts===0){el.innerHTML='<div style="font-size:11px;color:'+(isLt?'rgba(0,0,0,0.3)':'rgba(255,255,255,0.25)')+';padding:20px;text-align:center">No data yet</div>';return;}
if(cnt) cnt.textContent=D.pts+' readings';
var isLt=document.body.classList.contains('light');
var cardBg=isLt?'#fff':'rgba(255,255,255,0.04)';
var cardBdr=isLt?'rgba(0,0,0,0.07)':'rgba(255,255,255,0.08)';
var lblCol=isLt?'rgba(0,0,0,0.3)':'rgba(255,255,255,0.25)';
var divCol=isLt?'rgba(0,0,0,0.1)':'rgba(255,255,255,0.1)';
var h='';
for(var i=D.pts-1;i>=0;i--){
  var isNow=(i===D.pts-1);
  var _d=new Date(new Date().getTime()-(D.pts-1-i)*2*60000);
  var tstr=('0'+_d.getHours()).slice(-2)+':'+('0'+_d.getMinutes()).slice(-2)+':'+('0'+_d.getSeconds()).slice(-2);
  var tmp=D.hTemp&&D.hTemp[i]!==undefined?D.hTemp[i].toFixed(1)+'\u00b0':'--';
  var hum=D.hHum&&D.hHum[i]!==undefined?D.hHum[i].toFixed(0)+'%':'--';
  var aqi=D.hAQI&&D.hAQI[i]!==undefined?D.hAQI[i]:'--';
  var co2=D.hCO2&&D.hCO2[i]!==undefined?D.hCO2[i]:'--';
  var uv=D.hUV&&D.hUV[i]!==undefined?D.hUV[i]:'--';
  var pres=D.hPres&&D.hPres[i]!==undefined?(D.hPres[i]*0.02953).toFixed(2):'--';
  var soil=D.hSoil&&D.hSoil[i]!==undefined?D.hSoil[i]+'%':'--';
  var aqiCol=typeof aqi==='number'?(aqi<50?'#16a34a':aqi<100?'#d97706':'#dc2626'):lblCol;
  var co2Col=typeof co2==='number'?(co2<1000?'#16a34a':co2<1500?'#d97706':'#dc2626'):lblCol;
  var uvCol=typeof uv==='number'?(uv<=2?'#16a34a':uv<=5?'#d97706':'#dc2626'):lblCol;
  var rowBg=cardBg;
  var rowBdr=cardBdr;
  var nowTxt=null;
  var sep='<span style="color:'+divCol+';padding:0 4px;font-size:8px">|</span>';
  function v(lbl,val,col){var lc=nowTxt||lblCol;var vc=isNow?'#fff':col;return '<span style="font-size:6.5px;color:'+lc+';margin-right:2px">'+lbl+'</span><span style="font-size:8.5px;font-weight:700;color:'+vc+'">'+val+'</span>';}
  h+='<div style="background:'+rowBg+';border:0.5px solid '+rowBdr+';border-radius:8px;padding:6px 8px;margin-bottom:3px;display:flex;align-items:center;white-space:nowrap;overflow:hidden">';
  h+='<span style="font-size:8.5px;font-weight:700;color:'+(isNow?'#fff':lblCol)+';flex-shrink:0;margin-right:6px;min-width:44px">'+tstr+'</span>';
  h+=v('T',tmp,'#dc2626')+sep+v('H',hum,'#2563eb')+sep+v('AQI',aqi,aqiCol)+sep+v('CO\u2082',co2,co2Col)+sep+v('UV',uv,uvCol)+sep+v('P',pres,'#7c3aed')+sep+v('Soil',soil,'#0d9488');
  h+='</div>';
}
el.innerHTML=h;
}
function setNC(id,connected){
var el=document.getElementById(id);
if(!el)return;
el.innerHTML=connected?'':'<span class="nc-badge">Not connected</span>';
}
function rainPct(raw){return Math.max(0,Math.min(100,Math.round(100-raw/40.95)));}
function rainTxt(raw){return raw>3000?'Dry':raw>2000?'Damp':raw>1000?'Wet':'Heavy';}
function aqiCol(v){return v<50?'#dc2626':v<100?'#fbbf24':v<150?'#fb923c':'#f87171';}
function uvCol(v){return v<3?'#dc2626':v<6?'#fbbf24':v<8?'#fb923c':'#f87171';}
function co2Col(v){return v<800?'#dc2626':v<1000?'#fbbf24':'#f87171';}
function clearAlerts(){
  var box=document.getElementById('alertBox');
  if(box) box.innerHTML='<div class="no-alert">Alerts cleared</div>';
}

function setGreeting(){
  var h=new Date().getHours();
  var g=h<12?'Good Morning':h<17?'Good Afternoon':'Good Evening';
  var el=document.getElementById('ovGreeting');
  if(el) el.textContent=g;
}

function navTo(cat){
document.querySelectorAll('.nav-btn').forEach(function(b){b.classList.remove('on');});
document.getElementById('nb-home').classList.add('on');
document.getElementById('catTabs').style.display='flex';
curNav='home';
var tabs=document.querySelectorAll('.cat-tab');
for(var i=0;i<tabs.length;i++){
var oc=tabs[i].getAttribute('onclick')||'';
if(oc.indexOf("'"+cat+"'")>=0||oc.indexOf('"'+cat+'"')>=0){
showCat(cat,tabs[i]);
tabs[i].scrollIntoView({behavior:'smooth',block:'nearest',inline:'center'});
break;
}
}
}
function ov(id,val){ var e=document.getElementById(id); if(e) e.textContent=val; }
var lastFetch = Date.now();
setInterval(function(){
var ago = Math.round((Date.now()-lastFetch)/1000);
var el = document.getElementById('liveLabel');
if(el) el.textContent = ago < 5 ? 'Live' : ago < 60 ? ago+'s ago' : Math.floor(ago/60)+'m ago';
}, 1000);
async function tick(){
try{
var r=await fetch('/data');
D=await r.json();
f={};
if(D.flags){Object.keys(D.flags).forEach(function(k){f[k]=D.flags[k]===true||D.flags[k]==='true';});}
lastFetch = Date.now();
document.getElementById('liveLabel').textContent='Live';
function heroColor(id,val,good,warn){
var el=document.getElementById(id); if(!el) return;
el.style.color=val===null?'#fff':val<=good?'#dc2626':val<=warn?'#fb923c':'#ef4444';
}
setNC('ncTemp',f.dht); document.getElementById('hTemp').innerHTML=f.dht?D.temp.toFixed(1)+'<span class="big-unit"> °F</span>':'--<span class="big-unit"> °F</span>';
// heroColor removed for hTemp — CSS handles col-crimson .big color correctly
// Sensor reading bars
if(f.dht){
  var rbT=document.getElementById('rb-Temp');var rvT=document.getElementById('rv-Temp');
  if(rbT) rbT.style.width=Math.min(100,((D.temp/120)*100)).toFixed(1)+'%';
  if(rvT) rvT.textContent=D.temp.toFixed(1)+'°F';
  var rbH=document.getElementById('rb-Hum');var rvH=document.getElementById('rv-Hum');
  if(rbH) rbH.style.width=D.hum.toFixed(1)+'%';
  if(rvH) rvH.textContent=D.hum.toFixed(0)+'%';
}
if(f.dht&&D.hTemp&&D.hTemp.length>0){
// sTempNow removed (replaced by dew point) — update new elements
var Tc=(D.temp-32)/1.8,a=17.27,b=237.7;
var alpha2=(a*Tc/(b+Tc))+Math.log(D.hum/100);
var dpF=((b*alpha2/(a-alpha2))*9/5+32);
var dpSafe=isNaN(dpF)||!isFinite(dpF)?0:dpF;
var dpEl=document.getElementById('sDewPoint');
if(dpEl) dpEl.textContent=dpSafe.toFixed(0)+'°F';
var dpSt=document.getElementById('sDewStatus');
if(dpSt){var dpCelsius=isNaN(alpha2)?0:b*alpha2/(a-alpha2);dpSt.textContent=dpCelsius<10?'Dry':dpCelsius<13?'Comfortable':dpCelsius<16?'Sticky':dpCelsius<18?'Humid':'Oppressive';}
var fdEl=document.getElementById('sTempFeelDew');
var feel=(D.temp+D.hum*0.033-4).toFixed(0);
if(fdEl) fdEl.textContent='feels '+feel+'\u00b0 \u00b7 dew '+(isNaN(dpF)||!isFinite(dpF)?0:dpF).toFixed(0)+'\u00b0';
// Status pills
var trl=document.getElementById('sTempRangeLabel');
var hrl=document.getElementById('sHumRangeLabel');
if(trl){var ts2=D.temp<60?'Temp: Cold':D.temp<64?'Temp: Cool':D.temp<75?'Temp: Normal range':D.temp<95?'Temp: Warm':'Temp: Hot';var tc2=D.temp<64?'#1d4ed8':D.temp<75?'#15803d':D.temp<95?'#d97706':'#dc2626';trl.textContent=ts2;trl.style.color=tc2;trl.style.background=D.temp<64?'rgba(29,78,216,0.1)':D.temp<75?'rgba(22,163,74,0.1)':D.temp<95?'rgba(217,119,6,0.1)':'rgba(220,38,38,0.1)';}
if(hrl){var hs=D.hum<30?'Hum: Dry':D.hum<50?'Hum: Comfortable':D.hum<60?'Hum: Optimal':D.hum<70?'Hum: Humid':'Hum: Very Humid';var hc=D.hum<30?'#dc2626':D.hum<70?'#15803d':'#d97706';hrl.textContent=hs;hrl.style.color=hc;hrl.style.background=D.hum<30?'rgba(220,38,38,0.1)':D.hum<70?'rgba(22,163,74,0.1)':'rgba(217,119,6,0.1)';}
var stEl=document.getElementById('sTempStatus');
if(stEl){var ts=D.temp<60?'Cold':D.temp<64?'Cool':D.temp<75?'Normal':D.temp<95?'Warm':'Hot';var tc=D.temp<64?'#2563eb':D.temp<75?'#16a34a':D.temp<95?'#d97706':'#dc2626';stEl.textContent=ts;stEl.style.background=tc;}
var zoneEl=document.getElementById('sTempZone');
if(zoneEl){var zt=D.temp<64?'Cold':D.temp<75?'\u25cf Normal 64\u201375\u00b0F':D.temp<95?'\u25cf Warm 75\u201395\u00b0F':'\u25cf Critical above 95\u00b0F';var zc=D.temp<64?'#2563eb':D.temp<75?'#16a34a':D.temp<95?'#d97706':'#dc2626';zoneEl.textContent=zt;zoneEl.style.color=zc;}
document.getElementById('sTempNow') && (document.getElementById('sTempNow').textContent=D.temp.toFixed(1));
document.getElementById('sTempFeel').textContent=(D.temp+D.hum*0.033-4).toFixed(1);
// Dew point + Abs humidity
if(f.dht && D.temp>32 && D.hum>0){
  var Tc=(D.temp-32)/1.8,a=17.27,b=237.7;
  var alpha=(a*Tc/(b+Tc))+Math.log(D.hum/100);
  var dpC=b*alpha/(a-alpha),dpF=dpC*9/5+32;
  var dpSt=dpF<32?'Frost risk':dpF<50?'Dry':dpF<60?'Comfortable':dpF<70?'Humid':'Oppressive';
  var dpEl=document.getElementById('sDewPoint');
  var dpStEl=document.getElementById('sDewStatus');
  if(dpEl) dpEl.textContent=dpF.toFixed(1);
  if(dpStEl) dpStEl.textContent='°F · '+dpSt;
  var ah=216.7*(D.hum/100*6.112*Math.exp(17.67*Tc/(Tc+243.5))/(273.15+Tc));
  var ahEl=document.getElementById('sAbsHum');
  if(ahEl) ahEl.textContent=ah.toFixed(1);
}
document.getElementById('sTempMin').textContent=Math.min.apply(null,D.hTemp).toFixed(1);
document.getElementById('sTempMax').textContent=Math.max.apply(null,D.hTemp).toFixed(1);
}
if(f.dht&&D.pts>1){drawGraph('gcTemp',(D.hTemp&&D.hTemp.length>5?D.hTemp.slice(-5):D.hTemp),'#dc2626',undefined,undefined,'F');}
setNC('ncHum',f.dht); setNC('ncLightning',f.lightning);
document.getElementById('hHum').innerHTML=f.dht?D.hum.toFixed(0)+'<span class="big-unit"> %</span>':'--<span class="big-unit"> %</span>';
if(f.dht&&D.hHum&&D.hHum.length>0){
document.getElementById('sHumNow').textContent=D.hum.toFixed(0);
document.getElementById('sHumMin').textContent=Math.min.apply(null,D.hHum).toFixed(0);
document.getElementById('sHumMax').textContent=Math.max.apply(null,D.hHum).toFixed(0);
// Abs humidity: 6.112*e^(17.67*T/(T+243.5))*hum*2.1674/(273.15+T)
var Tc2=(D.temp-32)/1.8;
var absH=(6.112*Math.exp(17.67*Tc2/(Tc2+243.5))*D.hum*2.1674/(273.15+Tc2));
var absEl=document.getElementById('sAbsHum');if(absEl) absEl.textContent=absH.toFixed(1);
// Dew point for subtitle
var a2=17.27,b2=237.7,alpha3=(a2*Tc2/(b2+Tc2))+Math.log(D.hum/100);
var dp2=((b2*alpha3/(a2-alpha3))*9/5+32);
var feelDesc=D.hum<30?'feels dry':D.hum<50?'feels comfortable':D.hum<65?'feels humid':'feels muggy';
var fdEl2=document.getElementById('sHumFeelDew');if(fdEl2) fdEl2.textContent=feelDesc+' \u00b7 dew '+(isNaN(dp2)||!isFinite(dp2)?0:dp2).toFixed(0)+'\u00b0F';
// Zone band
var hzEl=document.getElementById('sHumZone');
if(hzEl){var hz=D.hum<30?'\u25cf Dry':D.hum<40?'\u25cf Below optimal':D.hum<60?'\u25cf Optimal 40\u201360%':D.hum<70?'\u25cf Above optimal':'\u25cf Muggy';var hzc=D.hum<30||D.hum>=70?'#dc2626':D.hum<40||D.hum>=60?'#d97706':'#16a34a';hzEl.textContent=hz;hzEl.style.color=hzc;}
// Status badge
var hsEl=document.getElementById('sHumStatus');
if(hsEl){var hs=D.hum<30?'Dry':D.hum<40?'Low':D.hum<60?'Optimal':D.hum<70?'High':'Muggy';var hsc=D.hum<30||D.hum>=70?'#dc2626':D.hum<40||D.hum>=60?'#d97706':'#16a34a';hsEl.textContent=hs;hsEl.style.background=hsc;}
}
if(f.dht&&D.pts>1){drawGraph('gcHum',(D.hHum&&D.hHum.length>5?D.hHum.slice(-5):D.hHum),'#60a5fa',0,100,'Percent');}
var rp=rainPct(D.rain);
document.getElementById('hRainPct').innerHTML=f.rain?rp+'<span class="big-unit"> %</span>':'--<span class="big-unit"> %</span>';
// Rain status badge + zone + subtitle
if(f.rain){
  var rt=rainTxt(D.rain);
  var rsBadge=document.getElementById('sRainStatus');
  if(rsBadge){var rsc=D.rain<500?'#dc2626':D.rain<2000?'#2563eb':'#16a34a';rsBadge.textContent=rt;rsBadge.style.background=rsc;}
  var rzEl=document.getElementById('sRainZone');
  if(rzEl){var rzc=D.rain<500?'#1e3a8a':D.rain<2000?'#2563eb':'#16a34a';rzEl.textContent='\u25cf '+rt;rzEl.style.color=rzc;}
  var rSubEl=document.getElementById('sRainSubtitle');
  if(rSubEl){var rsub=D.rain>3000?'surface dry \u00b7 no precipitation':D.rain>2000?'surface damp \u00b7 light moisture':D.rain>1000?'surface wet \u00b7 active rain':'submerged \u00b7 heavy rain';rSubEl.textContent=rsub;}
}
document.getElementById('hRainStatus').textContent=f.rain?rainTxt(D.rain):'--';
document.getElementById('hRainRaw').textContent=f.rain?D.rain:'--';
if(f.rain&&D.pts>1){
var rArr=D.hRain.map(function(v){return rainPct(v);
rArr=rArr&&rArr.length>5?rArr.slice(-5):rArr;});
drawGraph('gcRain',rArr,'#60a5fa',0,100,'Percent');
}
var lVal=f.lightning?(D.lightning?D.lightningKm.toFixed(1):'0'):'0';
document.getElementById('hLightning').innerHTML=lVal+'<span class="big-unit" style="color:rgba(109,40,217,0.35);"> mi</span>';
// Lightning new elements
var lsBadge=document.getElementById('sLightningStatus');
var lSubEl=document.getElementById('sLightningSubtitle');
var lLastEl=document.getElementById('sLightningLast');
var lDetEl=document.getElementById('sLightningDetect');
if(f.lightning){
  var struck=D.lightning&&D.lightningKm>0;
  if(lsBadge){var lsc=struck&&D.lightningKm<5?'#dc2626':struck&&D.lightningKm<15?'#d97706':'#16a34a';var lst=struck&&D.lightningKm<5?'Danger':struck&&D.lightningKm<15?'Caution':'Clear';lsBadge.textContent=lst;lsBadge.style.background=lsc;}
  if(lSubEl) lSubEl.textContent=struck?D.lightningKm.toFixed(1)+' mi away \u00b7 strike detected':'no strike detected';
  if(lLastEl) lLastEl.textContent=struck?D.lightningKm.toFixed(1)+' mi':'None';
  if(lDetEl){lDetEl.textContent='Active';lDetEl.style.color='#16a34a';}
} else {
  if(lsBadge){lsBadge.textContent='N/C';lsBadge.style.background='rgba(0,0,0,0.2)';}
  if(lSubEl) lSubEl.textContent='sensor not connected';
  if(lDetEl){lDetEl.textContent='N/C';lDetEl.style.color='rgba(0,0,0,0.3)';}
}
setNC('ncPres',f.bmp); setNC('ncWind',f.wind);
document.getElementById('hPres').innerHTML=f.bmp?(D.pres*0.02953).toFixed(2)+'<span class="big-unit" style="color:rgba(109,40,217,0.35);"> inHg</span>':'--<span class="big-unit" style="color:rgba(109,40,217,0.35);"> inHg</span>';
document.getElementById('hWind').innerHTML=f.wind?D.wind.toFixed(1)+'<span class="big-unit" style="color:rgba(109,40,217,0.35);"> mph</span>':'--<span class="big-unit" style="color:rgba(109,40,217,0.35);"> mph</span>';
if(f.bmp&&D.hPres&&D.hPres.length>0){
document.getElementById('sPresNow').textContent=(D.pres*0.02953).toFixed(2);
var presHg=D.pres*0.02953;var pc=presHg>30.12?'Clear':presHg>29.82?'Stable':presHg>29.53?'Changing':'Stormy';
document.getElementById('sPresCond').textContent=pc;
var _pb=document.getElementById('sPresStatus');if(_pb){_pb.textContent=pc;_pb.style.background=pc==='Clear'||pc==='Stable'?'#16a34a':pc==='Changing'?'#d97706':'#dc2626';}
var _ps=document.getElementById('sPresSubtitle');if(_ps){var _pd=window._ph&&window._ph.length>=2?(((window._ph[window._ph.length-1]-window._ph[0])>0.02)?'rising':'stable'):'stable';_ps.textContent=_pd+' · '+pc.toLowerCase();}
// Pressure trend + outlook
(function(){
  if(!window._ph) window._ph=[];
  if(D.pres>0) window._ph.push(D.pres);
  if(window._ph.length>6) window._ph.shift();
  var ph=window._ph, trend=0;
  if(ph.length>=3) trend=Math.round((ph[ph.length-1]-ph[0])*100)/100;
  var ptEl=document.getElementById('sPressTrend');
  var pdEl=document.getElementById('sPressTrendDir');
  var olEl=document.getElementById('sPredsOutlook');
  if(ptEl) ptEl.textContent=(trend>=0?'+':'')+trend.toFixed(2);
  if(pdEl) pdEl.textContent=trend>0.02?'Rising ↑':trend<-0.02?'Falling ↓':'Stable →';
  var p=D.pres||0;
  var outlook=p>30.12&&trend>=0?'Clear':p>30.12&&trend<0?'Changing':p>=29.53&&trend<-0.02?'Storm possible':p<29.53?'Storm likely':'Stable';
  if(olEl) olEl.textContent=outlook;
})();
document.getElementById('sPresMin').textContent=Math.min.apply(null,D.hPres).toFixed(0);
document.getElementById('sPresMax').textContent=Math.max.apply(null,D.hPres).toFixed(0);
}
if(f.wind){
document.getElementById('sWindNow').textContent=D.wind.toFixed(1);
var _wn=D.wind,_wb=_wn<1?0:_wn<4?1:_wn<8?2:_wn<13?3:_wn<18?4:_wn<25?5:_wn<31?6:7;
var _wd=['Calm','Light air','Light breeze','Gentle breeze','Moderate breeze','Fresh breeze','Strong breeze','Near gale'][_wb];
var _wc=_wn<7?'#16a34a':_wn<18?'#d97706':'#dc2626';
document.getElementById('sWindBft').textContent=_wb;
var _wbEl=document.getElementById('sWindStatus');if(_wbEl){_wbEl.textContent=_wn<7?'Calm':_wn<18?'Moderate':'Strong';_wbEl.style.background=_wc;}
var _wsEl=document.getElementById('sWindSubtitle');if(_wsEl)_wsEl.textContent='Beaufort '+_wb+' · '+_wd;
if(D.hWind&&D.hWind.length){var _wmn=document.getElementById('sWindMin');if(_wmn)_wmn.textContent=Math.min.apply(null,D.hWind).toFixed(1);
var _wmx=document.getElementById('sWindMax');if(_wmx)_wmx.textContent=Math.max.apply(null,D.hWind).toFixed(1);}
}
if(f.bmp&&D.pts>1){drawGraph('gcPres',(D.hPres&&D.hPres.length>5?D.hPres.slice(-5):D.hPres),'#c084fc',undefined,undefined,'inHg');}
if(f.wind&&D.pts>1){drawGraph('gcWind',(D.hWind&&D.hWind.length>5?D.hWind.slice(-5):D.hWind),'#c084fc',undefined,undefined,'mph');}
setNC('ncAQI',f.mq135); setNC('ncCO2',f.co2); setNC('ncDust',f.dust);
var ac=aqiCol(D.aqi),cc=co2Col(D.co2);
document.getElementById('hAQI').innerHTML=f.mq135?D.aqi+'<span class="big-unit" style="color:rgba(220,38,38,0.35);"> AQI</span>':'--<span class="big-unit" style="color:rgba(220,38,38,0.35);"> AQI</span>';
document.getElementById('hCO2').innerHTML=f.co2?D.co2+'<span class="big-unit" style="color:rgba(220,38,38,0.35);"> ppm</span>':'--<span class="big-unit" style="color:rgba(220,38,38,0.35);"> ppm</span>';
document.getElementById('hDust').innerHTML=f.dust?D.dust.toFixed(1)+'<span class="big-unit" style="color:rgba(220,38,38,0.35);"> μg/m³</span>':'--<span class="big-unit" style="color:rgba(220,38,38,0.35);"> μg/m³</span>';
if(f.dust){var _dr=D.dust<35?'Clean':D.dust<75?'Moderate':'Unhealthy';var _dc=D.dust<35?'#16a34a':D.dust<75?'#d97706':'#dc2626';var _dbEl=document.getElementById('sDustBadge');if(_dbEl){_dbEl.textContent=_dr;_dbEl.style.background=_dc;}var _dsEl=document.getElementById('sDustSubtitle');if(_dsEl)_dsEl.textContent=_dr.toLowerCase()+' · '+D.dust.toFixed(1)+' μg/m³';var _dnEl=document.getElementById('sDustNow');if(_dnEl)_dnEl.textContent=D.dust.toFixed(1);var _drtEl=document.getElementById('sDustRating');if(_drtEl){_drtEl.textContent=_dr;_drtEl.style.color=_dc;}}
if(f.mq135&&D.hAQI&&D.hAQI.length>0){
document.getElementById('sAQINow').textContent=D.aqi;
var ar=D.aqi<=50?'Good':D.aqi<=100?'Moderate':D.aqi<=150?'Sensitive':'Unhealthy';
var _ac=D.aqi<=50?'#16a34a':D.aqi<=100?'#d97706':D.aqi<=150?'#ea580c':'#dc2626';
var _arEl=document.getElementById('sAQIRate');if(_arEl){_arEl.textContent=ar;_arEl.style.color=_ac;}
var _abEl=document.getElementById('sAQIStatus');if(_abEl){_abEl.textContent=ar;_abEl.style.background=_ac;}
var _asEl=document.getElementById('sAQISubtitle');if(_asEl)_asEl.textContent=ar.toLowerCase()+' · '+D.aqi+' of 500';
document.getElementById('sAQIMin').textContent=Math.min.apply(null,D.hAQI);
document.getElementById('sAQIMax').textContent=Math.max.apply(null,D.hAQI);
}
if(f.co2){
document.getElementById('sCO2Now').textContent=D.co2;
var _cs=D.co2<800?'Fresh air':D.co2<1000?'Normal':D.co2<1500?'Elevated':'Danger';
var _cc=D.co2<1000?'#16a34a':D.co2<1500?'#d97706':'#dc2626';
var _csEl=document.getElementById('sCO2Status');if(_csEl){_csEl.textContent=_cs;_csEl.style.color=_cc;}
var _cbEl=document.getElementById('sCO2Badge');if(_cbEl){_cbEl.textContent=_cs;_cbEl.style.background=_cc;}
var _csubEl=document.getElementById('sCO2Subtitle');if(_csubEl)_csubEl.textContent=_cs.toLowerCase()+' · '+D.co2+' ppm';
}
if(f.mq135&&D.pts>1){drawGraph('gcAQI',(D.hAQI&&D.hAQI.length>5?D.hAQI.slice(-5):D.hAQI),'#f87171',0,500,'AQI');}
if(f.co2&&D.pts>1){drawGraph('gcCO2',(D.hCO2&&D.hCO2.length>5?D.hCO2.slice(-5):D.hCO2),'#f87171',undefined,undefined,'ppm');}
if(f.dust&&D.pts>1){drawGraph('gcDust',(D.hDust&&D.hDust.length>5?D.hDust.slice(-5):D.hDust),'#f87171',undefined,undefined,'ug/m3');}
setNC('ncTDS',f.tds); setNC('ncSoil',f.soil);
document.getElementById('hTDS').innerHTML=f.tds?D.tds+'<span class="big-unit" style="color:rgba(13,148,136,0.35);"> ppm</span>':'--<span class="big-unit" style="color:rgba(13,148,136,0.35);"> ppm</span>';
document.getElementById('hSoil').innerHTML=f.soil?D.soil+'<span class="big-unit" style="color:rgba(13,148,136,0.35);"> %</span>':'--<span class="big-unit" style="color:rgba(13,148,136,0.35);"> %</span>';
if(f.tds){
  var tq=D.tds<50?'Pure':D.tds<300?'Excellent':D.tds<600?'Acceptable':'Poor';
  var tc=D.tds<300?'#16a34a':D.tds<600?'#d97706':'#dc2626';
  var tuse=D.tds<50?'Drinking':D.tds<300?'Irrigation':D.tds<600?'Limited':'Not safe';
  document.getElementById('sTDSNow').textContent=D.tds;
  var tqEl=document.getElementById('sTDSQual');if(tqEl){tqEl.textContent=tq;tqEl.style.color=tc;}
  var tcEl=document.getElementById('sTDSCond');if(tcEl) tcEl.textContent=Math.round(D.tds*2);
  var tuEl=document.getElementById('sTDSUse');if(tuEl){tuEl.textContent=tuse;tuEl.style.color=tc;}
  var tbEl=document.getElementById('sTDSStatusBadge');if(tbEl){tbEl.textContent=tq;tbEl.style.background=tc;}
  var tsEl=document.getElementById('sTDSSubtitle');if(tsEl) tsEl.textContent=tq.toLowerCase()+' · '+tuse.toLowerCase();
}
if(f.soil){
  var ss=D.soil<25?'Dry':D.soil<60?'Optimal':D.soil<80?'Moist':'Waterlogged';
  var sc=D.soil<25?'#dc2626':D.soil<60?'#16a34a':D.soil<80?'#d97706':'#dc2626';
  var sirr=D.soil<25?'Water now':D.soil<35?'Water soon':D.soil<60?'Not needed':'Drain needed';
  document.getElementById('sSoilNow').textContent=D.soil;
  var ssEl=document.getElementById('sSoilStatus');if(ssEl){ssEl.textContent=ss;ssEl.style.color=sc;}
  var siEl=document.getElementById('sSoilIrr');if(siEl){siEl.textContent=sirr;siEl.style.color=sc;}
  var sbEl=document.getElementById('sSoilStatusBadge');if(sbEl){sbEl.textContent=ss;sbEl.style.background=sc;}
  var ssubEl=document.getElementById('sSoilSubtitle');if(ssubEl) ssubEl.textContent=ss.toLowerCase()+' · '+sirr.toLowerCase();
}
if(f.tds&&D.pts>1){drawGraph('gcTDS',(D.hTDS&&D.hTDS.length>5?D.hTDS.slice(-5):D.hTDS),'#2dd4bf',undefined,undefined,'ppm');}
if(f.soil&&D.pts>1){drawGraph('gcSoil',(D.hSoil&&D.hSoil.length>5?D.hSoil.slice(-5):D.hSoil),'#2dd4bf',0,100,'Percent');}
setNC('ncVib',f.vibration); setNC('ncSound',f.sound); setNC('ncLight',f.light); setNC('ncUV',f.uv);
var uvc=uvCol(D.uv);
if(f.vibration){
var _vEl=document.getElementById('hVib');if(_vEl){_vEl.textContent=D.vib?'Detected':'None';_vEl.style.color=D.vib?'#dc2626':'#16a34a';}
var _vsEl=document.getElementById('sVibStatus');if(_vsEl){_vsEl.textContent=D.vib?'Detected!':'None';_vsEl.style.color=D.vib?'#dc2626':'#16a34a';}
var _vbEl=document.getElementById('sVibBadge');if(_vbEl){_vbEl.textContent=D.vib?'Detected':'None';_vbEl.style.background=D.vib?'#dc2626':'#16a34a';}
var _vsubEl=document.getElementById('sVibSubtitle');if(_vsubEl)_vsubEl.textContent=D.vib?'vibration detected!':'no vibration detected';
}else{
var _vEl2=document.getElementById('hVib');if(_vEl2){_vEl2.textContent='N/C';_vEl2.style.color='rgba(0,0,0,0.3)';}
}
document.getElementById('hSound').innerHTML=f.sound?D.sound+'<span class="big-unit" style="color:rgba(194,65,12,0.35);"> dB</span>':'--<span class="big-unit" style="color:rgba(194,65,12,0.35);"> dB</span>';
document.getElementById('hLight').innerHTML=f.light?D.light.toFixed(0)+'<span class="big-unit" style="color:rgba(194,65,12,0.35);"> lux</span>':'--<span class="big-unit" style="color:rgba(194,65,12,0.35);"> lux</span>';
if(f.light){
var _lc=D.light<50?'Dark':D.light<200?'Dim':D.light<500?'Indoor':D.light<1000?'Bright':'Sunlight';
var _lcol=D.light<50?'#888':D.light<500?'#d97706':'#c2410c';
var _lnEl=document.getElementById('sLightNow');if(_lnEl)_lnEl.textContent=D.light.toFixed(0);
var _lcEl=document.getElementById('sLightCond');if(_lcEl){_lcEl.textContent=_lc;_lcEl.style.color=_lcol;}
var _lbEl=document.getElementById('sLightBadge');if(_lbEl){_lbEl.textContent=_lc;_lbEl.style.background=_lcol;}
var _lsEl=document.getElementById('sLightSubtitle');if(_lsEl)_lsEl.textContent=_lc.toLowerCase()+' · '+D.light.toFixed(0)+' lux';
}
document.getElementById('hUV').innerHTML=f.uv?D.uv+'<span class="big-unit" style="color:rgba(194,65,12,0.35);"> UV</span>':'--<span class="big-unit" style="color:rgba(194,65,12,0.35);"> UV</span>';
if(f.sound){
document.getElementById('sSoundNow').textContent=D.sound;
var _sl=D.sound<60?'Quiet':D.sound<85?'Moderate':'Harmful';
var _sc=D.sound<60?'#16a34a':D.sound<85?'#d97706':'#dc2626';
var _slEl=document.getElementById('sSoundLevel');if(_slEl){_slEl.textContent=_sl;_slEl.style.color=_sc;}
var _sbEl=document.getElementById('sSoundBadge');if(_sbEl){_sbEl.textContent=_sl;_sbEl.style.background=_sc;}
var _ssEl=document.getElementById('sSoundSubtitle');if(_ssEl)_ssEl.textContent=_sl.toLowerCase()+' · '+D.sound+' dB';
}
if(f.uv){
var _ur=D.uv<3?'Low':D.uv<6?'Moderate':D.uv<8?'High':D.uv<11?'Very High':'Extreme';
var _uc=D.uv<3?'#16a34a':D.uv<6?'#d97706':D.uv<8?'#ea580c':'#dc2626';
document.getElementById('sUVNow').textContent=D.uv;
var _urEl=document.getElementById('sUVRisk');if(_urEl){_urEl.textContent=_ur;_urEl.style.color=_uc;}
var _ubEl=document.getElementById('sUVBadge');if(_ubEl){_ubEl.textContent=_ur;_ubEl.style.background=_uc;}
var _uspf=D.uv<3?15:D.uv<6?30:50;
var _uspfEl=document.getElementById('sUVSPF');if(_uspfEl)_uspfEl.textContent=_uspf+'+';
var _uburn=D.uv>0?Math.round(100/D.uv):999;
var _uburnEl=document.getElementById('sUVBurn');if(_uburnEl)_uburnEl.textContent=D.uv>0?_uburn+' min':'--';
var _usubEl=document.getElementById('sUVSubtitle');if(_usubEl)_usubEl.textContent=_ur.toLowerCase()+' · spf '+_uspf+'+ recommended';
}
if(f.sound&&D.pts>1){drawGraph('gcSound',(D.hSound&&D.hSound.length>5?D.hSound.slice(-5):D.hSound),'#fb923c',undefined,undefined,'dB');}
if(f.light&&D.pts>1){drawGraph('gcLight',(D.hLight&&D.hLight.length>5?D.hLight.slice(-5):D.hLight),'#fb923c',undefined,undefined,'lux');}
if(f.uv&&D.pts>1){drawGraph('gcUV',(D.hUV&&D.hUV.length>5?D.hUV.slice(-5):D.hUV),'#fb923c',0,11,'UV idx');}
var ovActive = Object.values(f).filter(Boolean).length;
// ── OVERVIEW UPDATE ──────────────────────────────────────────
(function(){
if(f.dht){
  var tempEl=document.getElementById('ovTemp');
  if(tempEl) tempEl.textContent=D.temp.toFixed(1);
  var status=D.temp<60?'Cold':D.temp<77?'Normal':D.temp<95?'Warm':'Hot';
  var statusCol=D.temp<77?'#16a34a':D.temp<95?'#d97706':'#dc2626';
  var stEl=document.getElementById('ovTempStatus');
  if(stEl){stEl.textContent=status;stEl.style.background=statusCol;}
  var fdEl=document.getElementById('ovFeelDew');
  if(fdEl){
    var feel=(D.temp+D.hum*0.033-4).toFixed(1);
    var Tc=(D.temp-32)/1.8,a=17.27,b=237.7;
    var alpha=(a*Tc/(b+Tc))+Math.log(D.hum/100);
    var dpF=(b*alpha/(a-alpha))*9/5+32;
    fdEl.textContent='feels '+feel+'° · dew '+dpF.toFixed(0)+'°';
  }
  var humEl=document.getElementById('ovHum');
  if(humEl) humEl.textContent=D.hum.toFixed(0)+'%';
}
if(f.dht&&D.hTemp&&D.hTemp.length>0){
  var mn=Math.min.apply(null,D.hTemp),mx=Math.max.apply(null,D.hTemp);
  var hiEl=document.getElementById('ovHigh');
  var loEl=document.getElementById('ovLow');
  if(hiEl) hiEl.textContent=mx.toFixed(0)+'°';
  if(loEl) loEl.textContent=mn.toFixed(0)+'°';
  var rlEl=document.getElementById('ovRangeLabel');
  if(rlEl) rlEl.textContent=mn.toFixed(0)+'° — '+mx.toFixed(0)+'°';
  var range=mx-mn||1;
  var pct=Math.min(95,Math.max(5,((D.temp-mn)/range)*100));
  var dotEl=document.getElementById('ovRangeDot');
  if(dotEl) dotEl.style.left='calc('+pct+'% - 4px)';
}
if(f.mq135){
  var aqi=D.aqi;
  var aqiEl=document.getElementById('ovAQI');
  if(aqiEl) aqiEl.textContent=aqi;
  var aqiStatus=aqi<50?'Good':aqi<100?'Moderate':aqi<150?'Sensitive':'Unhealthy';
  var aqiCol=aqi<50?'#16a34a':aqi<100?'#d97706':'#dc2626';
  var aqiStEl=document.getElementById('ovAQIStatus');
  if(aqiStEl){aqiStEl.textContent=aqiStatus;aqiStEl.style.background=aqiCol;}
  var aqiBarEl=document.getElementById('ovAQIBar');
  if(aqiBarEl) aqiBarEl.style.width=Math.min(100,(aqi/500)*100)+'%';
  if(D.hAQI&&D.hAQI.length>0){
    var barsEl=document.getElementById('ovAQIBars');
    if(barsEl){
      var mx2=Math.max.apply(null,D.hAQI)||1;
      var divs=barsEl.querySelectorAll('div');
      var data=D.hAQI.slice(-8);
      for(var i=0;i<divs.length&&i<data.length;i++){
        divs[i].style.height=Math.max(8,(data[i]/mx2)*100)+'%';
        divs[i].style.background=i===divs.length-1?aqiCol:'rgba(21,128,61,0.2)';
      }
    }
  }
}
if(f.co2){
  var co2El=document.getElementById('ovCO2');
  if(co2El) co2El.textContent=D.co2;
  var co2St=document.getElementById('ovCO2Status');
  var co2Txt=D.co2<800?'Fresh':D.co2<1000?'Normal':D.co2<1500?'Stuffy':'Poor';
  var co2Col=D.co2<1000?'#16a34a':'#dc2626';
  if(co2St){co2St.textContent=co2Txt;co2St.style.color=co2Col;}
}
if(f.dust){
  var dustEl=document.getElementById('ovDust');
  if(dustEl) dustEl.textContent=D.dust.toFixed(0);
  var dustSt=document.getElementById('ovDustStatus');
  var dustTxt=D.dust<35?'Clean':D.dust<75?'Moderate':'Unhealthy';
  var dustCol=D.dust<35?'#16a34a':D.dust<75?'#d97706':'#dc2626';
  if(dustSt){dustSt.textContent=dustTxt;dustSt.style.color=dustCol;}
}
if(f.bmp){
  var presInHg=(D.pres*0.02953);
  var presEl=document.getElementById('ovPres');
  if(presEl) presEl.textContent=presInHg.toFixed(2);
  if(!window._ovPH) window._ovPH=[];
  window._ovPH.push(D.pres*0.02953);
  if(window._ovPH.length>6) window._ovPH.shift();
  var trend='Stable →';
  if(window._ovPH.length>=2){var t2=window._ovPH[window._ovPH.length-1]-window._ovPH[0];trend=t2>0.02?'Rising ↑':t2<-0.02?'Falling ↓':'Stable →';}
  var ptEl=document.getElementById('ovPressTrend');
  if(ptEl){ptEl.textContent=trend;ptEl.style.color='#7c3aed';}
}
if(f.wind){var wEl=document.getElementById('ovWind');if(wEl) wEl.textContent=D.wind.toFixed(1)+' mph wind';}
if(f.rain){
  var rp=Math.max(0,Math.min(100,Math.round(100-D.rain/40.95)));
  var rainEl=document.getElementById('ovRain');if(rainEl) rainEl.textContent=rp+'%';
  var rainSt=document.getElementById('ovRainStatus');
  if(rainSt) rainSt.textContent=D.rain>3000?'Dry':D.rain>2000?'Damp':D.rain>1000?'Wet':'Heavy rain';
}
if(f.lightning){
  var ltEl=document.getElementById('ovLightning');
  if(ltEl){ltEl.textContent=D.lightning?D.lightningKm.toFixed(1)+' mi away':'No lightning';ltEl.style.color=D.lightning?'#dc2626':'#16a34a';}
}
if(f.soil){
  var soilEl=document.getElementById('ovSoil');if(soilEl) soilEl.textContent=D.soil+'%';
  var soilBar=document.getElementById('ovSoilBar');if(soilBar) soilBar.style.width=D.soil+'%';
  var soilSt=document.getElementById('ovSoilStatus');
  var soilTxt=D.soil<25?'Dry — water needed':D.soil<60?'Good moisture':'Waterlogged';
  var soilCol=D.soil<25?'#dc2626':D.soil<60?'#16a34a':'#d97706';
  if(soilSt){soilSt.textContent=soilTxt;soilSt.style.color=soilCol;}
}
if(f.tds){
  var tdsEl=document.getElementById('ovTDS');if(tdsEl) tdsEl.textContent=D.tds+' ppm';
  var tdsSt=document.getElementById('ovTDSStatus');
  var tdsTxt=D.tds<50?'Pure':D.tds<300?'Excellent TDS':D.tds<600?'Acceptable':'Poor quality';
  var tdsCol=D.tds<300?'#16a34a':D.tds<600?'#d97706':'#dc2626';
  if(tdsSt){tdsSt.textContent=tdsTxt;tdsSt.style.color=tdsCol;}
}
if(f.uv){
  var uvEl=document.getElementById('ovUV');if(uvEl) uvEl.textContent='UV '+D.uv;
  var uvBar=document.getElementById('ovUVBar');if(uvBar) uvBar.style.width=Math.min(100,(D.uv/11)*100)+'%';
  var uvSt=document.getElementById('ovUVStatus');
  var uvTxt=D.uv<3?'Low risk':D.uv<6?'Moderate':D.uv<8?'High':'Very High';
  var uvCol=D.uv<3?'#16a34a':D.uv<6?'#d97706':'#dc2626';
  if(uvSt){uvSt.textContent=uvTxt;uvSt.style.color=uvCol;}
}
if(f.sound){
  var sndEl=document.getElementById('ovSound');if(sndEl) sndEl.textContent=D.sound+' dB';
  var sndSt=document.getElementById('ovSoundStatus');
  var sndTxt=D.sound<40?'Quiet':D.sound<60?'Normal':D.sound<85?'Loud':'Danger!';
  var sndCol=D.sound<60?'#16a34a':D.sound<85?'#d97706':'#dc2626';
  if(sndSt){sndSt.textContent=sndTxt;sndSt.style.color=sndCol;}
}
var cnt=Object.values(f).filter(Boolean).length;
})();
runStreamAI();
var co2el=document.getElementById('ovCO2');
if(co2el&&f.co2){co2el.style.color=D.co2<800?'#dc2626':D.co2<1000?'#fb923c':'#f87171';}
function lgSet(id, data) {
if (!data || data.length === 0) return;
var mn=Math.min.apply(null,data), mx=Math.max.apply(null,data);
var sm=data.reduce(function(a,b){return a+b;},0);
var avg=(sm/data.length);
var fmt=function(v){ return Math.abs(v)>=100?Math.round(v).toString():v.toFixed(1); };
var el;
el=document.getElementById(id+'Min'); if(el) el.textContent=fmt(mn);
el=document.getElementById(id+'Max'); if(el) el.textContent=fmt(mx);
el=document.getElementById(id+'Avg'); if(el) el.textContent=fmt(avg);
el=document.getElementById(id+'Now'); if(el) el.textContent=fmt(data[data.length-1]);
}

if(D.pts>0){
if(f.rain) lgSet('lgRain', D.hRain.map(function(v){return Math.max(0,Math.min(100,Math.round(100-v/40.95)));}));
}
var al=D.alerts;
var now=new Date();var ts=(now.getMonth()+1).toString().padStart(2,'0')+'-'+now.getDate().toString().padStart(2,'0')+'-'+now.getFullYear()+' '+now.getHours().toString().padStart(2,'0')+':'+now.getMinutes().toString().padStart(2,'0')+':'+now.getSeconds().toString().padStart(2,'0');
var alertColors={danger:{bg:'rgba(220,38,38,0.07)',border:'rgba(185,28,28,0.2)',dot:'#dc2626',lbl:'#dc2626',hdr:'rgba(220,38,38,0.06)',hdrbdr:'rgba(220,38,38,0.12)'},warn:{bg:'rgba(217,119,6,0.06)',border:'rgba(217,119,6,0.2)',dot:'#d97706',lbl:'#d97706',hdr:'rgba(217,119,6,0.06)',hdrbdr:'rgba(217,119,6,0.12)'},info:{bg:'rgba(22,163,74,0.06)',border:'rgba(22,163,74,0.2)',dot:'#16a34a',lbl:'#16a34a',hdr:'rgba(22,163,74,0.06)',hdrbdr:'rgba(22,163,74,0.12)'}};
var lvlNames={danger:'Danger',warn:'Warning',info:'Info'};
document.getElementById('alertBox').innerHTML=al.length===0
?'<div style="background:#fff;border:0.5px solid rgba(22,163,74,0.2);border-radius:12px;overflow:hidden"><div style="background:rgba(22,163,74,0.07);padding:8px 12px;border-bottom:0.5px solid rgba(22,163,74,0.1);display:flex;align-items:center;gap:6px"><div style="width:7px;height:7px;border-radius:50%;background:#16a34a"></div><span style="font-size:8px;color:#16a34a;font-weight:700;text-transform:uppercase;letter-spacing:0.5px">All Clear</span></div><div style="padding:10px 12px;font-size:11px;color:rgba(0,0,0,0.45)">All sensors reading within normal thresholds.</div></div>'
:al.map(function(a){var c=alertColors[a.level]||alertColors.warn;var lname=lvlNames[a.level]||a.level;var parts=a.msg.split(' — ');var title=parts[0];var detail=parts[1]||'';return '<div style="background:#fff;border:0.5px solid '+c.border+';border-radius:12px;overflow:hidden;margin-bottom:8px"><div style="background:'+c.hdr+';padding:6px 12px;border-bottom:0.5px solid '+c.hdrbdr+';display:flex;justify-content:space-between;align-items:center"><div style="display:flex;align-items:center;gap:6px"><div style="width:7px;height:7px;border-radius:50%;background:'+c.dot+'"></div><span style="font-size:8px;color:'+c.lbl+';font-weight:700;text-transform:uppercase;letter-spacing:0.5px">'+lname+'</span></div><span style="font-size:7px;color:rgba(0,0,0,0.3)">'+ts+'</span></div><div style="padding:9px 12px"><div style="font-size:12px;font-weight:700;color:#1c0a0a;margin-bottom:3px">'+title+'</div>'+(detail?'<div style="font-size:10px;color:rgba(0,0,0,0.45)">'+detail+'</div>':'')+'</div></div>';}).join('');
setGreeting();
if(curNav==='trends') drawFull();
if(curNav==='log') buildLog();

(function(){
  function zb(id,label,color){var e=document.getElementById(id);if(e){e.textContent='● '+label;e.style.color=color;}}
  if(f.dht){var h=D.hum;zb('zb_hum',h<30?'Dry':h<60?'Comfortable':h<70?'Muggy':'Humid',h<30?'#d97706':h<60?'#16a34a':h<70?'#2563eb':'#1e3a8a');}
  if(f.bmp){var ph=D.pres*0.02953;zb('zb_pres',ph>30.12?'High':ph>29.53?'Stable':ph>29.0?'Changing':'Storm',ph>30.12?'#d97706':ph>29.53?'#16a34a':ph>29.0?'#2563eb':'#1e3a8a');}
  if(f.wind){var w=D.wind;zb('zb_wind',w<7?'Calm':w<18?'Moderate':w<31?'Strong':'Gale',w<7?'#16a34a':w<18?'#d97706':w<31?'#ea580c':'#dc2626');}
  if(f.mq135){var a=D.aqi;zb('zb_aqi',a<=50?'Good':a<=100?'Moderate':a<=150?'Unhealthy':'Hazardous',a<=50?'#16a34a':a<=100?'#d97706':a<=150?'#ea580c':'#dc2626');}
  if(f.co2){var c=D.co2;zb('zb_co2',c<800?'Fresh':c<1000?'Normal':c<1500?'Elevated':'Danger',c<800?'#16a34a':c<1000?'#d97706':c<1500?'#ea580c':'#dc2626');}
  if(f.tds){var td=D.tds;zb('zb_tds',td<300?'Excellent':td<600?'Good':'Poor',td<300?'#16a34a':td<600?'#d97706':'#dc2626');}
  if(f.soil){var s=D.soil;zb('zb_soil',s<25?'Dry':s<60?'Optimal':s<80?'Moist':'Wet',s<25?'#d97706':s<60?'#16a34a':s<80?'#2563eb':'#1e3a8a');}
  if(f.uv){var u=D.uv;zb('zb_uv',u<3?'Low':u<6?'Moderate':u<8?'High':u<11?'Very High':'Extreme',u<3?'#16a34a':u<6?'#d97706':u<8?'#ea580c':'#dc2626');}
  if(f.sound){var snd=D.sound;zb('zb_sound',snd<60?'Quiet':snd<85?'Moderate':'Harmful',snd<60?'#16a34a':snd<85?'#d97706':'#dc2626');}
})();
}catch(e){console.log(e);}
}

function initPills(){
  var pm={'Temp':'#dc2626','Hum':'#60a5fa','Rain':'#60a5fa',
    'Pres':'#c084fc','Wind':'#c084fc','AQI':'#f87171','CO2':'#f87171','Dust':'#f87171',
    'TDS':'#2dd4bf','Soil':'#2dd4bf','Sound':'#fb923c','Light':'#fb923c','UV':'#fb923c'};
  Object.keys(pm).forEach(function(k){
    var el=document.getElementById('gp-'+k);
    if(!el) return;
    var col=pm[k];
    var r=parseInt(col.slice(1,3),16),g=parseInt(col.slice(3,5),16),b=parseInt(col.slice(5,7),16);
    el.style.background='';
    el.style.border='';
    el.style.borderColor='';
    el.style.color='';
    el.setAttribute('data-col',k);
  });
}

initPills();
setGreeting();
updateFabVisibility();
tick();setTimeout(tick,300);setInterval(tick,2000);

// ── STREAM AI + ML ────────────────────────────────────────────
function runStreamAI(){
  if(!D||!f) return;
  // Summary text
  var parts=[];
  if(f.dht){var t=D.temp;parts.push(t<60?'Cold at '+t.toFixed(0)+'°F':t<72?'Comfortable at '+t.toFixed(0)+'°F':t<85?'Warm at '+t.toFixed(0)+'°F':'Hot at '+t.toFixed(0)+'°F');}
  if(f.mq135) parts.push(D.aqi<50?'Air quality is good (AQI '+D.aqi+')':D.aqi<100?'Air quality is moderate (AQI '+D.aqi+')':'Air quality is poor — avoid prolonged outdoor exposure');
  if(f.co2&&D.co2>=1000) parts.push('CO₂ elevated at '+D.co2+' ppm — consider ventilating');
  if(f.uv&&D.uv>=3) parts.push(D.uv<6?'UV index '+D.uv+' — sunscreen advised':D.uv<8?'UV high ('+D.uv+') — limit sun exposure':'UV very high ('+D.uv+') — seek shade');
  if(f.rain){var rp=Math.max(0,Math.min(100,Math.round(100-D.rain/40.95)));if(rp>50) parts.push('Rain detected — surface wet');}
  if(!parts.length) parts.push('All sensors reading within normal ranges');
  var sumEl=document.getElementById('ovSumText'); if(sumEl) sumEl.textContent=parts.join('. ')+'.';
  var now=new Date(); var ts=(now.getHours()%12||12)+':'+(now.getMinutes()<10?'0':'')+now.getMinutes()+(now.getHours()>=12?' PM':' AM');
  var teEl=document.getElementById('ovSumTime'); if(teEl) teEl.textContent='Updated '+ts;
  // Tags
  var tags=[];
  if(f.mq135&&D.aqi<50&&f.dht&&D.temp>=60&&D.temp<=85) tags.push({t:'Safe to exercise',c:'#16a34a'});
  if(f.uv&&D.uv>=6) tags.push({t:'UV caution',c:'#d97706'});
  if(f.co2&&D.co2>=1000) tags.push({t:'Ventilate indoors',c:'#dc2626'});
  if(f.rain){var rp2=Math.max(0,Math.min(100,Math.round(100-D.rain/40.95)));if(rp2>50) tags.push({t:'Rain detected',c:'#2563eb'});}
  if(f.dht&&D.temp>=90) tags.push({t:'Heat advisory',c:'#dc2626'});
  var tagsEl=document.getElementById('ovSumTags');
  if(tagsEl) tagsEl.innerHTML=tags.map(function(tg){return '<span style="font-size:6.5px;font-weight:700;padding:2px 7px;border-radius:99px;color:#fff;background:'+tg.c+'">'+tg.t+'</span>';}).join('');
  // Earth action
  var ea=document.getElementById('ovEarthAction');
  if(ea){var s='';if(f.soil){s=D.soil<25?'⚠ Water needed — soil critically dry':D.soil<40?'Consider watering soon':D.soil<60?'✓ Soil moisture optimal':'⚠ Soil waterlogged';}if(f.tds&&D.tds>600) s+=(s?' · ':'')+'⚠ TDS high — water quality poor';if(!s) s='✓ Earth sensors normal';ea.textContent=s;ea.style.color=f.soil&&(D.soil<25||D.soil>80)||f.tds&&D.tds>600?'#dc2626':f.soil&&D.soil<40?'#d97706':'#16a34a';}
  // Hazards action
  var ha=document.getElementById('ovHazAction');
  if(ha){var h2='';if(f.uv){h2=D.uv<=2?'✓ UV safe':D.uv<=5?'Apply SPF 15+ if going outside':D.uv<=7?'⚠ Apply SPF 50+ · limit to 20 min outdoors':'⚠ Extreme UV — seek shade';}if(f.sound&&D.sound>85) h2+=(h2?' · ':'')+'⚠ Loud environment — protect hearing';if(!h2) h2='✓ Hazard levels safe';ha.textContent=h2;ha.style.color=f.uv&&D.uv>7||f.sound&&D.sound>85?'#dc2626':f.uv&&D.uv>5?'#d97706':'#16a34a';}
  // Anomaly detection (Z-score ML)
  var anomalies=[];
  [{arr:D.hCO2,flag:f.co2,name:'CO₂',unit:'ppm'},{arr:D.hAQI,flag:f.mq135,name:'AQI',unit:''},{arr:D.hSound,flag:f.sound,name:'Sound',unit:'dB'},{arr:D.hUV,flag:f.uv,name:'UV',unit:''}].forEach(function(h){
    if(!h.flag||!h.arr||h.arr.length<4) return;
    var n=h.arr.length,mean=h.arr.reduce(function(a,b){return a+b;},0)/n;
    var std=Math.sqrt(h.arr.reduce(function(a,b){return a+(b-mean)*(b-mean);},0)/n)||1;
    var z=Math.abs(h.arr[n-1]-mean)/std;
    if(z>2.5) anomalies.push({name:h.name,val:h.arr[n-1],unit:h.unit,mean:mean.toFixed(0),z:z.toFixed(1),delta:(h.arr[n-1]-mean)>0?'+':''+(h.arr[n-1]-mean).toFixed(0),level:z>3?'danger':'warn'});
  });
  // Alert box
  var alertBox=document.getElementById('alertBox');
  if(alertBox){
    var ea2=D.alerts||[];
    var mkCard=function(bg,bdr,dotC,lblC,label,title,body){return '<div style="background:'+bg+';border:0.5px solid '+bdr+';border-radius:12px;overflow:hidden;margin-bottom:6px"><div style="padding:8px 12px;border-bottom:0.5px solid rgba(0,0,0,0.07);display:flex;align-items:center;gap:6px"><div style="width:7px;height:7px;border-radius:50%;background:'+dotC+'"></div><span style="font-size:8px;color:'+lblC+';font-weight:700;text-transform:uppercase">'+label+'</span></div><div style="padding:10px 12px"><div style="font-size:11px;font-weight:700;color:#1c0a0a;margin-bottom:2px">'+title+'</div>'+(body?'<div style="font-size:10px;color:rgba(0,0,0,0.45)">'+body+'</div>':'')+'</div></div>';};
    var ah=anomalies.map(function(a){var c=a.level==='danger'?'#dc2626':'#d97706';return mkCard('rgba(0,0,0,0.03)','rgba(0,0,0,0.1)',c,c,'Anomaly · '+a.name,a.name+' spike — '+a.z+'σ above baseline','Current: '+a.val+' '+a.unit+' · Baseline: '+a.mean+' · Δ '+a.delta+' '+a.unit);}).join('');
    var rh='';
    if(ea2.length===0&&anomalies.length===0){rh=mkCard('rgba(22,163,74,0.06)','rgba(22,163,74,0.2)','#16a34a','#16a34a','All Clear','All sensors reading within normal thresholds','');}
    else{rh=ea2.map(function(a){var lc={'warn':'#d97706','danger':'#dc2626','info':'#16a34a'}[a.level]||'#888';var p=a.msg.split(' — ');return mkCard('#fff','rgba(0,0,0,0.1)',lc,lc,(a.level||'info').charAt(0).toUpperCase()+(a.level||'info').slice(1),(p[0]||a.msg),(p[1]||''));}).join('');}
    alertBox.innerHTML=ah+rh;
    var cnt=document.getElementById('alertCount');if(cnt){var tot=anomalies.length+ea2.length;cnt.textContent=tot>0?tot+' active':'All clear';cnt.style.background=tot>0?'rgba(220,38,38,0.1)':'rgba(22,163,74,0.1)';cnt.style.color=tot>0?'#b91c1c':'#16a34a';}
  }
}

// ── AI CHAT ───────────────────────────────────────────────────
var _chatH=[];
function openChat(){
  var ov=document.getElementById('aiOverlay'),bd=document.getElementById('aiBackdrop');
  if(ov) ov.style.display='flex';
  if(bd) bd.style.display='block';
  var ctx=[];
  if(D&&f){if(f.dht)ctx.push(D.temp.toFixed(0)+'°F');if(f.dht)ctx.push('Hum '+D.hum.toFixed(0)+'%');if(f.mq135)ctx.push('AQI '+D.aqi);if(f.co2)ctx.push('CO₂ '+D.co2);if(f.uv)ctx.push('UV '+D.uv);if(f.bmp)ctx.push((D.pres*0.02953).toFixed(2)+' inHg');if(f.soil)ctx.push('Soil '+D.soil+'%');}
  var ce=document.getElementById('aiCtxTags');
  if(ce) ce.innerHTML=ctx.map(function(c){return '<span style="font-size:9px;background:rgba(0,0,0,0.05);color:rgba(0,0,0,0.55);padding:3px 10px;border-radius:99px;font-weight:500;white-space:nowrap;border:0.5px solid rgba(0,0,0,0.08)">'+c+'</span>';}).join('');
  // Show intro message if no messages yet
  var msgs=document.getElementById('aiMessages');
  if(msgs&&msgs.children.length<=1){
    msgs.innerHTML='';
    var intro=document.createElement('div');
    intro.style.cssText='background:#f8f4f0;color:#1c0a0a;border-radius:14px 14px 14px 4px;padding:12px 14px;font-size:11px;line-height:1.65;max-width:92%;border:0.5px solid rgba(0,0,0,0.07)';
    var h=new Date().getHours();
    var greet=h<12?'Good morning':h<17?'Good afternoon':'Good evening';
    var tmp=D&&f&&f.dht?D.temp.toFixed(0)+'°F':'--';
    var aqiS=D&&f&&f.mq135?(D.aqi<50?'good':'moderate'):'--';
    intro.textContent=greet+'! I’m STREAM AI. Right now it’s '+tmp+' in Boulder with '+aqiS+' air quality. Ask me anything about your sensor readings — conditions, trends, or what the data means.';
    msgs.appendChild(intro);
    // Suggested questions
    var sugg=['Is current air quality within safe occupancy thresholds?','Should ventilation systems be adjusted based on CO₂ levels?','Summarize current environmental risk factors','Are any sensor readings outside recommended ranges?'];
    var sDiv=document.createElement('div');
    sDiv.style.cssText='display:flex;flex-direction:column;gap:6px;margin-top:10px;width:100%';
    sugg.forEach(function(q){var b=document.createElement('div');b.style.cssText='font-size:10px;color:#b91c1c;background:#fff;border:0.5px solid rgba(185,28,28,0.25);border-radius:10px;padding:8px 12px;cursor:pointer;font-weight:500;width:100%;text-align:left;line-height:1.3;box-shadow:0 1px 3px rgba(0,0,0,0.04)';b.textContent=q;b.onclick=function(){document.getElementById('aiInput').value=q;sendChat();};msgs.appendChild(b);});
    msgs.appendChild(sDiv);
  }
  setTimeout(function(){var i=document.getElementById('aiInput');if(i)i.focus();},150);
}
function closeChat(){
  var ov=document.getElementById('aiOverlay'),bd=document.getElementById('aiBackdrop');
  if(ov) ov.style.display='none'; if(bd) bd.style.display='none';
}
function sendChat(){
  var inp=document.getElementById('aiInput');
  if(!inp||!inp.value.trim()) return;
  var msg=inp.value.trim(); inp.value='';
  var msgs=document.getElementById('aiMessages');
  // Clear intro cards on first message
  if(_chatH.length===0&&msgs){msgs.innerHTML='';}
  function addMsg(txt,role){var d=document.createElement('div');d.style.cssText=role==='user'?'background:#b91c1c;color:#fff;border-radius:14px 14px 4px 14px;padding:10px 13px;font-size:11px;line-height:1.55;max-width:82%;align-self:flex-end':'background:#f8f4f0;color:#1c0a0a;border-radius:14px 14px 14px 4px;padding:10px 13px;font-size:11px;line-height:1.65;max-width:90%;border:0.5px solid rgba(0,0,0,0.07)';d.textContent=txt;if(msgs){msgs.appendChild(d);msgs.scrollTop=msgs.scrollHeight;}}
  addMsg(msg,'user'); _chatH.push({role:'user',content:msg});
  var td=document.createElement('div');td.style.cssText='background:#f0e6d6;border-radius:8px;padding:6px 10px;width:44px;display:flex;gap:3px;align-items:center';td.innerHTML='<div style="width:4px;height:4px;border-radius:50%;background:rgba(0,0,0,0.25)"></div><div style="width:4px;height:4px;border-radius:50%;background:rgba(0,0,0,0.25)"></div><div style="width:4px;height:4px;border-radius:50%;background:rgba(0,0,0,0.25)"></div>';
  if(msgs){msgs.appendChild(td);msgs.scrollTop=msgs.scrollHeight;}
  var ctx2=[];if(D&&f){if(f.dht)ctx2.push('Temp:'+D.temp.toFixed(1)+'°F Hum:'+D.hum.toFixed(0)+'%');if(f.bmp)ctx2.push('Pres:'+(D.pres*0.02953).toFixed(2)+'inHg');if(f.mq135)ctx2.push('AQI:'+D.aqi);if(f.co2)ctx2.push('CO2:'+D.co2+'ppm');if(f.uv)ctx2.push('UV:'+D.uv);if(f.soil)ctx2.push('Soil:'+D.soil+'%');if(f.rain)ctx2.push('Rain:'+Math.round(100-D.rain/40.95)+'%');}
  var _sys='You are STREAM AI for SOONER STREAM in Boulder, CO. Answer in 1-3 sentences using the live sensor data. Readings: '+ctx2.join(', ');
fetch('https://api.anthropic.com/v1/messages',{method:'POST',headers:{'Content-Type':'application/json','x-api-key':'XXXXXX','anthropic-version':'2023-06-01','anthropic-dangerous-direct-browser-access':'true'},body:JSON.stringify({model:'claude-haiku-4-5-20251001',max_tokens:200,system:_sys,messages:_chatH.slice(-6)})})
  .then(function(r){if(!r.ok){return r.text().then(function(t){throw new Error('HTTP '+r.status+': '+t.substring(0,100));});}return r.json();}).then(function(d){if(td.parentNode)td.parentNode.removeChild(td);var rep=(d.content&&d.content[0]&&d.content[0].text)||'No response.';addMsg(rep,'assistant');_chatH.push({role:'assistant',content:rep});})
  .catch(function(e){if(td.parentNode)td.parentNode.removeChild(td);addMsg(e.message||'Connection failed. Check API key and internet.','assistant');});
}
function renderAlerts(){tick();setTimeout(function(){runStreamAI();},100);}
function updateFabVisibility(){
  var fab=document.getElementById('aiFab');
  if(fab) fab.style.display=(curNav==='home'||curNav==='trends'||curNav==='alerts'||curNav==='log')?'flex':'none';
}


function runUseCaseAnalysis(){
  var ctx=[];
  if(D&&f){
    if(f.dht) ctx.push('Temp '+D.temp.toFixed(1)+'°F, Humidity '+D.hum.toFixed(0)+'%');
    if(f.co2) ctx.push('CO₂ '+D.co2+'ppm');
    if(f.mq135) ctx.push('AQI '+D.aqi);
    if(f.uv) ctx.push('UV index '+D.uv);
    if(f.bmp) ctx.push('Pressure '+(D.pres*0.02953).toFixed(2)+' inHg');
    if(f.soil) ctx.push('Soil moisture '+D.soil+'%');
    if(f.tds) ctx.push('Water TDS '+D.tds+' ppm');
    if(f.sound) ctx.push('Sound '+D.sound+' dB');
    if(f.dust) ctx.push('PM2.5 '+D.dust+' μg/m³');
    if(f.wind) ctx.push('Wind '+D.wind+' mph');
    if(f.rain){var rp=Math.max(0,Math.min(100,Math.round(100-D.rain/40.95)));ctx.push('Rain '+rp+'%');}
  }

  var prompts = {
    residential: 'You are an environmental advisor for a residential home. Given these sensor readings: '+ctx.join(', ')+'. In 2-3 sentences, assess comfort and health conditions, mention if anything needs attention, and give one practical tip for the homeowner.',
    commercial: 'You are a building facilities manager analyzing office environmental data. Given these sensor readings: '+ctx.join(', ')+'. In 2-3 sentences, assess ASHRAE compliance, occupant comfort, and ventilation needs. Flag anything that could affect productivity or requires HVAC adjustment.',
    industrial: 'You are an industrial safety officer. Given these sensor readings: '+ctx.join(', ')+'. In 2-3 sentences, assess OSHA compliance, worker safety risks, and any readings that exceed industrial thresholds. Recommend immediate actions if needed.',
    agricultural: 'You are an agricultural environmental specialist. Given these sensor readings: '+ctx.join(', ')+'. In 2-3 sentences, assess conditions for crop health and growth, evaluate soil and air quality for farming, and recommend any irrigation or environmental adjustments.'
  };

  var _prompt = prompts[curUseCase] || prompts.residential;
  fetch('https://api.anthropic.com/v1/messages',{
    method:'POST',
    headers:{'Content-Type':'application/json',
      'x-api-key':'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',
      'anthropic-version':'2023-06-01',
      'anthropic-dangerous-direct-browser-access':'true'},
    body:JSON.stringify({model:'claude-haiku-4-5-20251001',max_tokens:150,
      messages:[{role:'user',content:_prompt}]})
  }).then(function(r){return r.json();}).then(function(d){
    var txt=(d.content&&d.content[0]&&d.content[0].text)||'Unable to analyze.';
    var el=document.getElementById('ucText'); if(el) el.textContent=txt;
    var te=document.getElementById('ucTime');
    if(te){var now=new Date();te.textContent='Updated '+(now.getHours()%12||12)+':'+(now.getMinutes()<10?'0':'')+now.getMinutes()+(now.getHours()>=12?' PM':' AM');}
  }).catch(function(e){
    var el=document.getElementById('ucText'); if(el) el.textContent='Analysis unavailable — check internet connection.';
  });
}
window.addEventListener('resize',function(){if(curNav==='trends')drawFull();else tick();});</script>
</body>
</html>)rawliteral");
}

// ── SETUP ────────────────────────────────────────────────────
void setup(){
  Serial.begin(115200);
  Serial.println("=== SENSORFIELD booting ===");
  pinMode(PIN_LED,OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
pinMode(LED_YELLOW, OUTPUT);
pinMode(LED_RED, OUTPUT);
// test all 3 on boot
digitalWrite(LED_GREEN, HIGH); 
digitalWrite(LED_YELLOW, HIGH); 
digitalWrite(LED_RED, HIGH);
delay(1000);
digitalWrite(LED_GREEN, LOW); 
digitalWrite(LED_YELLOW, LOW); 
digitalWrite(LED_RED, LOW);
  pinMode(PIN_VIBRATION,INPUT_PULLUP);
  pinMode(PIN_DUST_LED,OUTPUT);
  digitalWrite(PIN_DUST_LED,HIGH);
  if(SENSOR_WIND){pinMode(PIN_WIND,INPUT_PULLUP);attachInterrupt(digitalPinToInterrupt(PIN_WIND),windISR,FALLING);}
  Wire.begin(21,22);
  if(SENSOR_DHT) dht.begin();
  if(SENSOR_BMP){if(!bmp.begin(0x76)){if(!bmp.begin(0x77))Serial.println("BMP not found");}}
  if(SENSOR_LIGHT){if(!lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE,0x23)){if(!lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE,0x5C))Serial.println("BH1750 not found");}}
  if(SENSOR_UV) uvSensor.begin(VEML6070_1_T);
  if(SENSOR_CO2){co2Serial.begin(9600,SERIAL_8N1,16,17);Serial.println("CO2 ready");}
  // ── Start AP (always) ──────────────────────────────────────
  WiFi.mode(strlen(STA_SSID)>0 ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(SSID, PASSWORD);
  Serial.print("AP started: "); Serial.println(WiFi.softAPIP());
  dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
  // mDNS works on both AP and STA — start immediately
  if(MDNS.begin("soonerstream")){
    Serial.println("mDNS ready: http://soonerstream.local");
  }

  // ── Connect to external WiFi for AI chat (optional) ────────
  if(strlen(STA_SSID) > 0){
    WiFi.begin(STA_SSID, STA_PASS);
    Serial.print("Connecting to WiFi");
    int attempts = 0;
    while(WiFi.status() != WL_CONNECTED && attempts < 20){
      delay(500); Serial.print("."); attempts++;
    }
    if(WiFi.status() == WL_CONNECTED){
      staConnected = true;
      Serial.print("\nWiFi connected! STA IP: ");
      Serial.println(WiFi.localIP());
    } else {
      Serial.println("\nWiFi failed - AP only mode");
    }
  }
  server.on("/",handleRoot);
  server.on("/data",handleData);
  server.on("/hotspot-detect.html",handleHotspot);
  server.on("/library/test/success.html",handleHotspot);
  server.on("/ncsi.txt",handleHotspot);
  server.on("/connecttest.txt",handleHotspot);
  server.on("/redirect",handleCaptive);
  server.on("/canonical.html",handleHotspot);
  server.on("/success.txt",handleHotspot);
  server.onNotFound(handleCaptive);
  server.begin();
  startTime=millis(); lastWind=millis();
  for(int i=0;i<3;i++){digitalWrite(PIN_LED,HIGH);delay(100);digitalWrite(PIN_LED,LOW);delay(100);}
  Serial.println("=== Ready ===");
}

// ── LOOP ─────────────────────────────────────────────────────
void loop(){
  dnsServer.processNextRequest();
  server.handleClient();
  if(millis()-lastRead>=READ_INTERVAL){
    lastRead=millis();
    readAll();
    digitalWrite(PIN_LED,HIGH);delay(40);digitalWrite(PIN_LED,LOW);
    Serial.printf("T=%.1f H=%.1f P=%.2f W=%.1f Rain=%d AQI=%d CO2=%d Dust=%.1f TDS=%d Soil=%d UV=%d Light=%.0f Sound=%d Vib=%d\n",
      valTemp,valHum,valPres,valWind,valRain,valAQI,valCO2,valDust,valTDS,valSoil,valUV,valLight,valSound,(int)valVib);
  }
}