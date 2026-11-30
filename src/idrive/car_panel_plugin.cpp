// libNbtCarPanel.so - "Car Panel" under Multimedia (user 2026-11-24): the car data the trip computer widget showed over
// Android Auto, now as an iDrive page of its own with more values. Page 10 has kLines labels (raDataModel 100..), filled
// once a second while the page has the focus from:
//   - CDS properties (subscribed 3 s after create, as the Android Auto plugin does; one this NBT does not know answers
//     '{"error":...}' and stays "--"); the first value of each goes to /fs/ram3/nbt-carpanel.log
//   - /fs/ram3/nbt-aa-tripkombi (nbt_knob, from the cluster: trip start, duration, distance, averages)
#include "bmw_plugin_app.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <signal.h>
#include <new>
#ifdef NBT_OPEN_TOOLCHAIN
#include "qnx_spawn_compat.h"   // the open sysroot has no <spawn.h>
#else
#include <spawn.h>
#endif
extern char** environ;

namespace {
const unsigned kPage=10, kFocus=1, kFirstModel=100, kLines=17;
const char* const kLog="/fs/ram3/nbt-carpanel.log";
const char* const kKombi="/fs/ram3/nbt-aa-tripkombi";

long long now_ms() { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (long long)t.tv_sec*1000+t.tv_nsec/1000000; }
void plog(const char* what) {
    struct stat st;
    int flags=O_WRONLY|O_CREAT|O_APPEND;
    if(stat(kLog,&st)==0&&st.st_size>32768)flags=O_WRONLY|O_CREAT|O_TRUNC;
    int fd=open(kLog,flags,0644);
    if(fd<0)return;
    char line[240]; int n=snprintf(line,sizeof(line),"%lld %s\n",now_ms()/1000,what);
    if(n>0&&write(fd,line,(size_t)n)<0){}
    close(fd);
}

// CDS names as in BimmerGestalt's IDriveConnectKit; the first eight are car-proven on this NBT (2026-11-23)
const char* const kNames[]={"driving.speedActual","sensors.fuel","driving.averageConsumption","driving.averageSpeed",
    "engine.consumption","sensors.temperatureExterior","engine.temperature","sensors.battery",
    "engine.RPMSpeed","driving.odometer","sensors.temperatureInterior","controls.headlights","sensors.PDCStatus",
    "navigation.GPSPosition","navigation.GPSExtendedInfo","driving.drivingStyle","vehicle.VIN","driving.parkingBrake",
    // car 2026-11-24: no battery voltage or oil pressure in this NBT's CDS (sensors.batteryVoltage, engine.oilPressure: 400)
    "driving.steeringWheel",
    // user 2026-11-24: throttle, and the electric-car values (all "not available" on this petrol F07, for EVs)
    "driving.acceleratorPedal","engine.electricVehicleMode","driving.displayRangeElectricVehicle","driving.SOCHoldState",
    "sensors.SOCBattery","driving.electricalPowerDistribution","vehicle.units"};
enum { kSpeed, kFuel, kAvgCons, kAvgSpeed, kConsCounter, kOutside, kEngineTemp, kBattery, kRpm, kOdometer, kInside,
       kLights, kPdc, kGps, kGpsExt, kStyle, kVin, kParkBrake, kSteer, kPedal, kEvMode, kEvRange, kSocHold, kSoc,
       kPowerDist, kUnits, kCount };
typedef char NamesMatch[(sizeof(kNames)/sizeof(kNames[0])==kCount)?1:-1];
char g_value[kCount][200];
bool g_logged[kCount];

void cdsText(const bmw::BasicString<unsigned short>& v,char* out,size_t size) {
    const unsigned short* p=*reinterpret_cast<const unsigned short* const*>(&v);   // data_ = the UTF-16 text itself
    size_t n=0;
    while(p&&p[n]&&n<size-1){out[n]=p[n]<0x80?(char)p[n]:'?';++n;}
    out[n]=0;
}
template<int I> bool onCds(void*,const bmw::BasicString<unsigned short>& v) {
    cdsText(v,g_value[I],sizeof(g_value[I]));
    if(!g_logged[I]){
        g_logged[I]=true;
        char line[240];snprintf(line,sizeof(line),"CDS %s = '%s'",kNames[I],g_value[I]);
        plog(line);
    }
    return true;
}
bool (*const kFns[kCount])(void*,const bmw::BasicString<unsigned short>&)={&onCds<0>,&onCds<1>,&onCds<2>,&onCds<3>,
    &onCds<4>,&onCds<5>,&onCds<6>,&onCds<7>,&onCds<8>,&onCds<9>,&onCds<10>,&onCds<11>,&onCds<12>,&onCds<13>,
    &onCds<14>,&onCds<15>,&onCds<16>,&onCds<17>,&onCds<18>,&onCds<19>,&onCds<20>,&onCds<21>,&onCds<22>,&onCds<23>,
    &onCds<24>,&onCds<25>};

// a number after "key": in a CDS value; false for an error answer or a missing key
bool num(int i,const char* key,double* out) {
    if(!strncmp(g_value[i],"{\"error\"",8))return false;   // driving.steeringWheel has an "error":0 field of its own
    char k[48];snprintf(k,sizeof(k),"\"%s\":",key);
    const char* p=strstr(g_value[i],k);
    return p&&sscanf(p+strlen(k),"%lf",out)==1;
}
// a quoted text after "key":
bool str(int i,const char* key,char* out,size_t size) {
    char k[48];snprintf(k,sizeof(k),"\"%s\":\"",key);
    const char* p=strstr(g_value[i],k);
    if(!p)return false;
    p+=strlen(k);
    size_t n=0;
    while(p[n]&&p[n]!='"'&&n<size-1){out[n]=p[n];++n;}
    out[n]=0;
    return n>0;
}
// "key=value" line of nbt_knob's file
bool kombi(const char* text,const char* key,int* out) {
    char k[24];snprintf(k,sizeof(k),"%s=",key);
    for(const char* p=text;(p=strstr(p,k));++p)
        if(p==text||p[-1]=='\n')return sscanf(p+strlen(k),"%d",out)==1&&*out>=0;
    return false;
}
// "--" or the formatted value
// v by pointer: read after the num() call in the same argument list has filled it (argument order is unspecified)
void fmt(char* out,size_t size,bool ok,const char* format,const double* v) {
    if(ok)snprintf(out,size,format,*v); else snprintf(out,size,"--");
}

// The car's display units, vehicle.units (car 2026-11-24, UK car: '"consumption":2,"temperature":1,"fuel":2,
// "distance":2'; codes as BimmerGestalt's: distance 1 km / 2 mi, consumption 1 L/100km / 2 mpg UK / 3 mpg US / 4 km/L,
// fuel 1 L / 2 UK gal / 3 US gal, temperature 1 C / 2 F). The CDS averages and the cluster's trip values come in these
// units already; speed, range, tank, odometer and temperatures come metric and are converted.
struct Units { int dist, cons, fuel, temp; } g_u={1,1,1,1};
void readUnits() {
    double v;
    if(num(kUnits,"distance",&v))g_u.dist=(int)v;
    if(num(kUnits,"consumption",&v))g_u.cons=(int)v;
    if(num(kUnits,"fuel",&v))g_u.fuel=(int)v;
    if(num(kUnits,"temperature",&v))g_u.temp=(int)v;
}
bool miles() { return g_u.dist==2; }
double dist(double km) { return miles()?km/1.609344:km; }
const char* distU() { return miles()?"mi":"km"; }
const char* speedU() { return miles()?"mph":"km/h"; }
double fuelQ(double l) { return g_u.fuel==2?l/4.54609:g_u.fuel==3?l/3.785411:l; }
const char* fuelU() { return g_u.fuel==2||g_u.fuel==3?"gal":"L"; }
// L/100km <-> the display unit (the same formula both ways)
double consConv(double v) { return g_u.cons==2?282.481/v:g_u.cons==3?235.215/v:g_u.cons==4?100.0/v:v; }
const char* consU() { return g_u.cons==2?"mpg":g_u.cons==3?"mpg (US)":g_u.cons==4?"km/L":"L/100km"; }
double temp(double c) { return g_u.temp==2?c*9/5+32:c; }
const char* tempU() { return g_u.temp==2?"F":"C"; }

// instantaneous consumption in L/h: engine.consumption is a counter (wraps at 65536), not a rate (car 2026-11-23). Unit
// guess as nbt_decoder's widget: microlitres per count (decoder.fuelscale = microlitres per count x 1000, default 1000),
// the rate over the last 5 s.
bool instantLh(double* lh) {
    enum { kSamples=6 };
    static long long when[kSamples];
    static long count[kSamples];
    static int n;
    static long scale=-1;
    if(scale<0){
        scale=1000;
        if(FILE* f=fopen("/var/opt/hmi/data/rw/NbtAndroidAutoRT/decoder.fuelscale","r")){long v;if(fscanf(f,"%ld",&v)==1&&v>0)scale=v;fclose(f);}
    }
    double c;
    if(!num(kConsCounter,"consumption",&c))return false;
    if(n==kSamples){for(int i=1;i<kSamples;++i){when[i-1]=when[i];count[i-1]=count[i];}--n;}
    when[n]=now_ms();count[n]=(long)c;++n;
    if(n<2||when[n-1]-when[0]<1000)return false;
    long counts=0;
    for(int i=1;i<n;++i){long d=count[i]-count[i-1];if(d<0)d+=65536;counts+=d;}
    *lh=counts/((when[n-1]-when[0])/1000.0)*0.0036*scale/1000.0;
    return true;
}

// Flat-road trip consumption (user 2026-11-25): climbing costs fuel, going down saves some; the trip's net climb (GPS
// altitude now minus at the trip's start) as fuel, m g h / (energy per litre x engine efficiency), taken off the trip's
// fuel. 2000 kg (F07 with driver), 32 MJ/L x 25 % = 8 MJ of work per litre. The start altitude and tank level are kept on
// flash with the cluster's trip start time, so a head-unit restart in the middle of a trip keeps them.
const double kMassKg=2000, kWorkJPerL=8e6;
const char* const kTripAlt="/var/opt/hmi/data/rw/NbtAndroidAutoRT/carpanel.trip";
struct TripStart { bool altOk, tankOk; double alt, tank; };
// the values at this trip's start ("start alt tank", "-" = not known then); a new trip stores the current ones
TripStart tripStart(const char* start,bool altOk,double alt,bool tankOk,double tank) {
    TripStart r={false,false,0,0};
    char buf[80]="",key[24],sa[16],st[16];
    int fd=open(kTripAlt,O_RDONLY);
    if(fd>=0){ssize_t n=read(fd,buf,sizeof(buf)-1);close(fd);buf[n>0?n:0]=0;}
    if(sscanf(buf,"%23s %15s %15s",key,sa,st)>=2&&!strcmp(key,start)){
        r.altOk=sscanf(sa,"%lf",&r.alt)==1;
        r.tankOk=sscanf(st,"%lf",&r.tank)==1;
        return r;
    }
    if(!strcmp(start,"--:--")||(!altOk&&!tankOk))return r;
    char l[80];int n=snprintf(l,sizeof(l),"%s ",start);
    n+=altOk?snprintf(l+n,sizeof(l)-n,"%.0f ",alt):snprintf(l+n,sizeof(l)-n,"- ");
    n+=tankOk?snprintf(l+n,sizeof(l)-n,"%.0f\n",tank):snprintf(l+n,sizeof(l)-n,"-\n");
    fd=open(kTripAlt,O_WRONLY|O_CREAT|O_TRUNC,0644);   // a new trip
    if(fd>=0){if(write(fd,l,(size_t)n)<0){}close(fd);}
    r.altOk=altOk;r.alt=alt;r.tankOk=tankOk;r.tank=tank;
    return r;
}

// CDS sends a property only when it changes (car 2026-11-24: no outside temperature for minutes): until then, the value
// the Android Auto plugin has (/fs/ram3/nbt-aa-trip, "name json" per line)
void seed() {
    char buf[1600];
    int fd=open("/fs/ram3/nbt-aa-trip",O_RDONLY);
    if(fd<0)return;
    ssize_t n=read(fd,buf,sizeof(buf)-1);close(fd);
    buf[n>0?n:0]=0;
    for(int i=0;i<kCount;++i){
        if(g_logged[i])continue;
        const size_t l=strlen(kNames[i]);
        for(const char* p=buf;p&&*p;p=strchr(p,'\n')?strchr(p,'\n')+1:0){
            if(strncmp(p,kNames[i],l)||p[l]!=' ')continue;
            size_t k=0;p+=l+1;
            while(p[k]&&p[k]!='\n'&&k<sizeof(g_value[i])-1){g_value[i][k]=p[k];++k;}
            g_value[i][k]=0;
            break;
        }
    }
    // the Android Auto plugin's single-value files
    const struct { int i; const char* file; } one[]={{kLights,"/fs/ram3/nbt-aa-headlights"},{kPdc,"/fs/ram3/nbt-aa-pdc"}};
    for(unsigned j=0;j<sizeof(one)/sizeof(one[0]);++j){
        if(g_logged[one[j].i]||(fd=open(one[j].file,O_RDONLY))<0)continue;
        n=read(fd,g_value[one[j].i],sizeof(g_value[0])-1);close(fd);
        g_value[one[j].i][n>0?n:0]=0;
    }
}

class Panel : public bmw::Runnable {
public:
    bmw::PluginApp* app; bool focused, active;
    Panel():app(0),focused(false),active(false) {}
    void start() { if(!active&&app){active=true;app->post(this,0);} }
    void line(unsigned i,const char* text) {
        app->updateModel(kFirstModel+i,text);
        // what the page shows, for checking against the car's screen
        int fd=open("/fs/ram3/nbt-carpanel.lines",i?O_WRONLY|O_APPEND:O_WRONLY|O_CREAT|O_TRUNC,0644);
        if(fd>=0){char b[120];int n=snprintf(b,sizeof(b),"%u %s\n",kFirstModel+i,text);if(n>0&&write(fd,b,(size_t)n)<0){}close(fd);}
    }
    void run() {
        active=false;
        if(!app||!focused)return;
        seed();
        char a[40],b[40],c[40],t[96];
        double x,y;
        char kb[256]="";
        {int fd=open(kKombi,O_RDONLY);if(fd>=0){ssize_t n=read(fd,kb,sizeof(kb)-1);close(fd);kb[n>0?n:0]=0;}}
        readUnits();
        unsigned L=0;
        double speed=0;
        const bool speedOk=num(kSpeed,"speedActual",&speed);
        snprintf(a,sizeof(a),"--");
        if(speedOk)snprintf(a,sizeof(a),"%.0f %s",dist(speed),speedU());
        snprintf(t,sizeof(t),"Speed  %s",a);line(L++,t);
        fmt(b,sizeof(b),num(kRpm,"RPMSpeed",&y),"%.0f rpm",&y);
        fmt(c,sizeof(c),num(kPedal,"position",&x)&&x<=100,"%.0f %%",&x);
        snprintf(t,sizeof(t),"Engine  %s      Throttle  %s",b,c);line(L++,t);
        snprintf(a,sizeof(a),"--");snprintf(b,sizeof(b),"--");
        if(num(kFuel,"range",&x))snprintf(a,sizeof(a),"%.0f %s",dist(x),distU());
        if(num(kFuel,"tanklevel",&y))snprintf(b,sizeof(b),g_u.fuel==1?"%.0f %s":"%.1f %s",fuelQ(y),fuelU());
        snprintf(t,sizeof(t),"Range  %s      Fuel left  %s",a,b);line(L++,t);
        snprintf(a,sizeof(a),"--");
        if(instantLh(&x)){
            if(speedOk&&speed>=5)snprintf(a,sizeof(a),"%.1f %s",consConv(x/speed*100.0),consU());
            else snprintf(a,sizeof(a),"%.2f %s/h",fuelQ(x),fuelU());
        }
        snprintf(t,sizeof(t),"Consumption now  %s",a);line(L++,t);
        // trip (cluster, display units): start, duration, distance, averages
        int v,w,h=0,m;
        char start[16]="--:--";
        if(strstr(kb,"start=")&&sscanf(strstr(kb,"start=")+6,"%d:%d",&v,&w)==2&&v>=0)snprintf(start,sizeof(start),"%d:%02d",v,w);
        kombi(kb,"hours",&h);
        if(kombi(kb,"minutes",&m))snprintf(b,sizeof(b),h>0?"%d:%02d h":"%d min",h>0?h:m,m);
        else snprintf(b,sizeof(b),"--");
        const bool tripDistOk=kombi(kb,"km",&v);
        const double tripDist=tripDistOk?v:0;   // display unit
        if(tripDistOk)snprintf(c,sizeof(c),"%d %s",v,distU()); else snprintf(c,sizeof(c),"--");
        snprintf(t,sizeof(t),"Trip  started %s   %s   %s",start,b,c);line(L++,t);
        double avg=0;   // trip average consumption, display unit
        bool avgOk=kombi(kb,"cons",&v)&&v<4095&&v>0;
        if(avgOk)avg=v/10.0; else avgOk=num(kAvgCons,"averageConsumption2",&avg)&&avg>0;
        fmt(a,sizeof(a),avgOk,g_u.cons==1?"%.1f L/100km":g_u.cons==4?"%.1f km/L":"%.1f mpg",&avg);
        if(kombi(kb,"speed",&v)&&v<4095)snprintf(b,sizeof(b),"%d.%d %s",v/10,v%10,speedU());
        else if(num(kAvgSpeed,"averageSpeed2",&x))snprintf(b,sizeof(b),"%.1f %s",x,speedU());
        else snprintf(b,sizeof(b),"--");
        snprintf(t,sizeof(t),"Trip average  %s   %s",a,b);line(L++,t);
        // fuel used (user 2026-11-25): the car's trip average x the trip distance, and the tank level at the start minus
        // now; combined weighted by their errors: computer about 5 %, tank about 1.5 L (whole litres, sloshing). More
        // than 2 L more in the tank than at the start = refuelled: computer only.
        const double tripKm=miles()?tripDist*1.609344:tripDist;
        const bool compOk=avgOk&&tripDistOk&&tripKm>0;
        const double compL=compOk?consConv(avg)*tripKm/100.0:0;
        double tankNow=0,alt=0;
        const bool tankNowOk=num(kFuel,"tanklevel",&tankNow);
        const bool altOk=num(kGpsExt,"altitude",&alt);
        const TripStart ts=tripStart(start,altOk,alt,tankNowOk,tankNow);
        const bool tankOk=ts.tankOk&&tankNowOk&&ts.tank-tankNow>-2;
        const double tankL=tankOk?ts.tank-tankNow:0;
        double usedL=compL;
        bool usedOk=compOk;
        if(compOk&&tankOk){
            const double sc=0.05*compL+0.05,wc=1/(sc*sc),wt=1/(1.5*1.5);
            usedL=(compL*wc+(tankL>0?tankL:0)*wt)/(wc+wt);
        } else if(tankOk&&tankL>0){usedL=tankL;usedOk=true;}
        snprintf(a,sizeof(a),"--");snprintf(b,sizeof(b),"--");snprintf(c,sizeof(c),"--");
        if(usedOk)snprintf(a,sizeof(a),"%.2f %s",fuelQ(usedL),fuelU());
        if(compOk)snprintf(b,sizeof(b),"%.2f",fuelQ(compL));
        if(tankOk)snprintf(c,sizeof(c),"%.1f",fuelQ(tankL));
        snprintf(t,sizeof(t),"Trip fuel used  %s   (computer %s, tank %s)",a,b,c);line(L++,t);
        snprintf(a,sizeof(a),"--");snprintf(b,sizeof(b),"--");
        if(ts.altOk&&altOk){
            const double climb=alt-ts.alt;
            snprintf(b,sizeof(b),"%+.0f m",climb);
            const double flatL=usedL-kMassKg*9.81*climb/kWorkJPerL;
            if(usedOk&&tripKm>=1&&flatL>0)
                snprintf(a,sizeof(a),g_u.cons==1?"%.1f L/100km":g_u.cons==4?"%.1f km/L":"%.1f mpg",consConv(flatL/tripKm*100.0));
        }
        snprintf(t,sizeof(t),"Trip on the flat  %s   (climbed %s)",a,b);line(L++,t);
        snprintf(a,sizeof(a),"--");snprintf(b,sizeof(b),"--");
        if(num(kOutside,"temperatureExterior",&x))snprintf(a,sizeof(a),"%.1f %s",temp(x),tempU());
        if(num(kInside,"temperatureInterior",&y))snprintf(b,sizeof(b),"%.1f %s",temp(y),tempU());
        snprintf(t,sizeof(t),"Outside  %s      Inside  %s",a,b);line(L++,t);
        snprintf(a,sizeof(a),"--");snprintf(b,sizeof(b),"--");
        if(num(kEngineTemp,"engine",&x))snprintf(a,sizeof(a),"%.0f %s",temp(x),tempU());
        if(num(kEngineTemp,"oil",&y))snprintf(b,sizeof(b),"%.0f %s",temp(y),tempU());
        snprintf(t,sizeof(t),"Coolant  %s      Oil  %s",a,b);line(L++,t);
        fmt(a,sizeof(a),num(kBattery,"battery",&x)&&x<=100,"%.0f %%",&x);
        snprintf(b,sizeof(b),"--");
        if(num(kOdometer,"odometer",&y)&&y<16777215)snprintf(b,sizeof(b),"%.0f %s",dist(y),distU());   // 16777215 = not known yet
        snprintf(t,sizeof(t),"Battery  %s      Odometer  %s",a,b);line(L++,t);
        snprintf(a,sizeof(a),num(kLights,"headlights",&x)?(x>0?"on":"off"):"--");
        snprintf(b,sizeof(b),num(kParkBrake,"parkingBrake",&y)?(y==2?"on":"off"):"--");   // user 2026-11-24: 2 = on
        snprintf(c,sizeof(c),num(kPdc,"PDCStatus",&x)?(x==1?"on":"off"):"--");
        snprintf(t,sizeof(t),"Lights  %s    Parking brake  %s    PDC  %s",a,b,c);line(L++,t);
        snprintf(a,sizeof(a),"--");
        if(altOk)snprintf(a,sizeof(a),"%.0f %s",miles()?alt*3.28084:alt,miles()?"ft":"m");
        fmt(b,sizeof(b),num(kGpsExt,"heading",&y),"%.0f deg",&y);
        snprintf(t,sizeof(t),"Altitude  %s      Heading  %s",a,b);line(L++,t);
        fmt(a,sizeof(a),num(kSteer,"angle",&x),"%.0f deg",&x);
        snprintf(t,sizeof(t),"Steering angle  %s",a);line(L++,t);
        // electric car: 4093 / 15 / 255 / an error answer = not available ("--"; car 2026-11-24, petrol F07)
        const bool evRange=num(kEvRange,"displayRangeElectricVehicle",&x)&&x<4093;
        const bool soc=num(kSoc,"SOCBattery",&y)&&y<=100;
        snprintf(a,sizeof(a),"--");
        if(evRange)snprintf(a,sizeof(a),"%.0f %s",dist(x),distU());
        fmt(b,sizeof(b),soc,"%.0f %%",&y);
        snprintf(t,sizeof(t),"EV range  %s      High-voltage battery  %s",a,b);line(L++,t);
        const bool evMode=num(kEvMode,"electricVehicleMode",&x)&&x<15;
        fmt(a,sizeof(a),evMode,"%.0f",&x);
        fmt(b,sizeof(b),evMode&&num(kSocHold,"SOCHoldState",&y),"%.0f",&y);
        snprintf(t,sizeof(t),"EV mode  %s      Charge hold  %s",a,b);line(L++,t);
        if(L<kLines-1&&g_value[kPowerDist][0]&&strncmp(g_value[kPowerDist],"{\"error\"",8)){   // format not known yet
            snprintf(t,sizeof(t),"Power  %.70s",g_value[kPowerDist]);line(L++,t);
        }
        if(!str(kVin,"VIN",a,sizeof(a)))snprintf(a,sizeof(a),"--");
        snprintf(t,sizeof(t),"VIN (last 7)  %s",a);line(L++,t);
        while(L<kLines)line(L++,"");
        active=true;app->post(this,1000);
    }
};
Panel g_panel;

class CdsSubscribe : public bmw::Runnable {
public:
    bmw::PluginApp* app;
    CdsSubscribe():app(0) {}
    void run() {
        if(!app)return;
        for(int i=0;i<kCount;++i){
            bmw::BasicString<char> n(kNames[i]);
            bmw::CdsDelegate d={app,kFns[i]};
            app->cdsAddPropertyChangedEventHandler(n,0,d);
        }
        plog("CDS handlers registered");
    }
};
CdsSubscribe g_cds;

// Probe (user 2026-11-24: list everything the car sends): with cds.probe in the package, every CDS name known from
// BimmerGestalt's IDriveConnectKit is subscribed and each one's first 3 answers go to /fs/ram3/nbt-cds-probe.log
// ('{"error":400}' = not in this NBT).
const char* const kProbe[]={
    "climate.ACCompressor","climate.ACMode","climate.ACSystemTemperatures","climate.airConditionerCompressor",
    "climate.residualHeat","climate.stationaryHeating",
    "communication.currentCallInfo","communication.lastCallInfo",
    "controls.convertibleTop","controls.headlights","controls.lights","controls.startStopLED","controls.sunroof",
    "controls.windowDriverFront","controls.windowDriverRear","controls.windowPassengerFront",
    "controls.windowPassengerRear","controls.windshieldWiper",
    "driving.acceleration","driving.acceleratorPedal","driving.averageConsumption","driving.averageSpeed",
    "driving.brakeContact","driving.clutchPedal","driving.DSCActive","driving.displayRangeElectricVehicle",
    "driving.drivingStyle","driving.ecoRangeWon","driving.electricalPowerDistribution","driving.gear",
    "driving.keyPosition","driving.mode","driving.odometer","driving.parkingBrake","driving.SOCHoldState",
    "driving.speedActual","driving.speedDisplayed","driving.steeringWheel",
    "engine.ACCompressor","engine.consumption","engine.electricVehicleMode","engine.info","engine.RPMSpeed",
    "engine.rangeCalc","engine.temperature",
    "entertainment.multimedia","entertainment.radioFrequency","entertainment.radioStation",
    "hmi.graphicalContext","hmi.iDrive",
    "navigation.currentPositionDetailedInfo","navigation.finalDestination","navigation.GPSExtendedInfo",
    "navigation.GPSPosition","navigation.guidanceStatus","navigation.nextDestination",
    "navigation.nextDestinationDetailedInfo",
    "sensors.battery","sensors.batteryTemp","sensors.fuel","sensors.lowBattery","sensors.PDCRangeFront",
    "sensors.PDCRangeRear","sensors.PDCStatus","sensors.seatOccupiedPassenger","sensors.seatOccupiedRearLeft",
    "sensors.seatOccupiedRearRight","sensors.SOCBattery","sensors.temperatureExterior","sensors.temperatureInterior",
    "vehicle.country","vehicle.language","vehicle.systemTime","vehicle.type","vehicle.units","vehicle.unitSpeed",
    "vehicle.VIN"};
enum { kProbes=sizeof(kProbe)/sizeof(kProbe[0]) };
int g_probeSeen[kProbes];
template<int I> bool onProbe(void*,const bmw::BasicString<unsigned short>& v) {
    if(g_probeSeen[I]++>=3)return true;
    char text[200];cdsText(v,text,sizeof(text));
    int fd=open("/fs/ram3/nbt-cds-probe.log",O_WRONLY|O_CREAT|O_APPEND,0644);
    if(fd<0)return true;
    char line[300];int n=snprintf(line,sizeof(line),"%lld %s = %s\n",now_ms()/1000,kProbe[I],text);
    if(n>0&&write(fd,line,(size_t)n)<0){}
    close(fd);
    return true;
}
template<int I> struct ProbeAll {
    static void add(bmw::PluginApp* app) {
        ProbeAll<I-1>::add(app);
        bmw::BasicString<char> n(kProbe[I-1]);
        bmw::CdsDelegate d={app,&onProbe<I-1>};
        app->cdsAddPropertyChangedEventHandler(n,0,d);
    }
};
template<> struct ProbeAll<0> { static void add(bmw::PluginApp*) {} };
class Probe : public bmw::Runnable {
public:
    bmw::PluginApp* app;
    Probe():app(0) {}
    void run() { if(app){ProbeAll<kProbes>::add(app);plog("CDS probe registered");} }
};
Probe g_probe;

bool pageFocus(void*,const bmw::Parcel& p) {
    bool focused=false;p.readBool(focused);
    g_panel.focused=focused;
    if(focused)g_panel.start();
    return true;
}

// --- fault codes (user 2026-11-25): pages 12 (read) and 14 (clear) run nbt_dtc from the package and show its lines ---
// Clear only when page 13 ("Clear the fault memory ...?") got the focus less than 2 minutes before and not in the first
// 30 s after the HMI start (the HMI may restore the last page after a reboot), at most once a minute.
// Each line is a button (60.. on 12, 80.. on 14, hidden when empty) to page 600+line: the code's details (nbt_dtc's
// text after the tab), wrapped into models 240..; back from there does not read / clear again (user 2026-11-25).
const unsigned kDtcRead=12, kDtcAsk=13, kDtcClear=14, kDtcModel=200, kDtcLines=16, kDetailState=600,
               kDetailModel=240, kDetailLines=16, kReadButton=60, kClearButton=80, kPropVisible=3;
const char* const kDtcOut="/fs/ram3/nbt-dtc.txt";
long mono_s() { return (long)(now_ms()/1000); }
long g_dtcAsk=-100000, g_dtcCleared=-100000, g_created=0, g_detailLeft=-100000;
const char* g_detail[kDtcLines];
const char* g_row[kDtcLines];
const size_t kWrap=44;   // the Car Panel shows ~50 characters per line (its data lines, car 2026-11-25)
// s[0..len) word-wrapped into out[n..max); lines after the first get indent
void wrap(const char* s,size_t len,char (*out)[72],unsigned& n,unsigned max,const char* indent) {
    const size_t in=strlen(indent);
    bool first=true;
    while(len&&n<max){
        const size_t width=first?kWrap:kWrap-in;
        size_t take=len;
        if(take>width){
            take=width;
            while(take>width/2&&s[take]!=' ')--take;
            while(take>1&&(s[take]&0xC0)==0x80)--take;   // not inside a UTF-8 character (German texts)
        }
        snprintf(out[n++],sizeof(out[0]),"%s%.*s",first?"":indent,(int)take,s);
        while(take<len&&s[take]==' ')++take;
        s+=take;len-=take;first=false;
    }
}
class DtcView : public bmw::Runnable {
public:
    bmw::PluginApp* app; long started; bool active;
    DtcView():app(0),started(0),active(false) {}
    // one row per line (the screen cuts long ones; the code's page shows it wrapped, user 2026-11-25)
    void show(const char* const* lines,const char* const* details,unsigned n) {
        static bmw::Parcel* yes; if(!yes)yes=new bmw::Parcel(true);
        static bmw::Parcel* no; if(!no)no=new bmw::Parcel(false);
        for(unsigned i=0;i<kDtcLines;++i){
            app->updateModel(kDtcModel+i,i<n?lines[i]:"");
            app->setProperty(kReadButton+i,kPropVisible,i<n?*yes:*no);
            app->setProperty(kClearButton+i,kPropVisible,i<n?*yes:*no);
            g_row[i]=i<n?lines[i]:0;
            g_detail[i]=i<n&&details?details[i]:0;
        }
    }
    void show(const char* line) { show(&line,0,1); }
    void run() {
        active=false;
        if(!app)return;
        int fd=open(kDtcOut,O_RDONLY);
        if(fd<0){
            if(mono_s()-started<120){active=true;app->post(this,500);return;}
            show("No answer from nbt_dtc");return;
        }
        static char buf[65536];
        ssize_t n=read(fd,buf,sizeof(buf)-1);close(fd);
        buf[n>0?n:0]=0;
        const char* lines[kDtcLines]; const char* details[kDtcLines]; unsigned count=0;
        for(char* p=buf;*p&&count<kDtcLines;){
            lines[count]=p;
            char* nl=strchr(p,'\n');
            if(nl)*nl=0;
            char* tab=strchr(p,'\t');
            if(tab)*tab=0;
            details[count++]=tab?tab+1:0;
            if(!nl)break;
            p=nl+1;
        }
        show(lines,details,count);
        plog("fault codes shown");
    }
};
DtcView g_dtc;
void dtcRun(const char* what) {
    g_dtc.show(!strcmp(what,"clear")?"Clearing, then reading again (up to 2 minutes) ...":"Reading all control units (up to a minute) ...");
    unlink(kDtcOut);
    int nul=open("/dev/null",O_RDWR);
    if(nul<0)return;
    int fdmap[3]={nul,nul,nul};
    struct inheritance inh;
    memset(&inh,0,sizeof(inh));
    inh.flags=SPAWN_SETGROUP|SPAWN_SETSIGDEF|SPAWN_SETSIGMASK|SPAWN_NOZOMBIE;
    inh.pgroup=SPAWN_NEWPGROUP;
    sigfillset(&inh.sigdefault);
    sigemptyset(&inh.sigmask);
    char cmd[200];
    snprintf(cmd,sizeof(cmd),"/var/opt/hmi/data/rw/NbtAndroidAutoRT/nbt_dtc %s > %s.tmp 2>&1; mv %s.tmp %s",what,kDtcOut,kDtcOut,kDtcOut);
    char* argv[]={(char*)"/bin/sh",(char*)"-c",cmd,0};
    spawn("/bin/sh",3,fdmap,&inh,argv,environ);   // the HMI's environment: its LD_LIBRARY_PATH finds libsocket
    close(nul);
    char line[80];snprintf(line,sizeof(line),"fault codes: %s",what);plog(line);
    g_dtc.started=mono_s();
    if(!g_dtc.active){g_dtc.active=true;g_dtc.app->post(&g_dtc,1000);}
}
bool dtcReadFocus(void*,const bmw::Parcel& p) {
    bool focused=false;p.readBool(focused);
    if(focused&&g_dtc.app&&mono_s()-g_detailLeft>2)dtcRun("read");
    return true;
}
bool dtcAskFocus(void*,const bmw::Parcel& p) {
    bool focused=false;p.readBool(focused);
    if(focused)g_dtcAsk=mono_s();
    return true;
}
bool dtcClearFocus(void*,const bmw::Parcel& p) {
    bool focused=false;p.readBool(focused);
    if(!focused||!g_dtc.app||mono_s()-g_detailLeft<=2)return true;
    const long t=mono_s();
    const char* why=t-g_created<30?"Not in the first 30 s after start":t-g_dtcAsk>120?"Open the question page again":
                    t-g_dtcCleared<60?"Cleared less than a minute ago":0;
    if(why){g_dtc.show(why);plog(why);return true;}
    g_dtcCleared=t;
    dtcRun("clear");
    return true;
}
// the line's code, then its details word-wrapped, a new line per " / " paragraph
const unsigned kDetailIndex[kDtcLines]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
bool detailFocus(void* self,const bmw::Parcel& p) {
    bool focused=false;p.readBool(focused);
    if(!focused){g_detailLeft=mono_s();return true;}
    if(!g_dtc.app)return true;
    const unsigned i=*static_cast<const unsigned*>(self);
    static char text[kDetailLines][72];
    unsigned n=0;
    const char* d=g_detail[i];
    if(g_row[i]){   // "12 DME engine: 180001" of the line
        const char* sp=strchr(g_row[i],':');
        sp=sp?strchr(sp+2,' '):0;
        wrap(g_row[i],sp?(size_t)(sp-g_row[i]):strlen(g_row[i]),text,n,kDetailLines,"  ");
    }
    while(d&&*d&&n<kDetailLines){
        const char* end=strstr(d," / ");
        wrap(d,end?(size_t)(end-d):strlen(d),text,n,kDetailLines,"  ");
        d=end?end+3:0;
    }
    for(unsigned k=0;k<kDetailLines;++k)g_dtc.app->updateModel(kDetailModel+k,k<n?text[k]:"");
    return true;
}

int g_handlerObject=0;   // a null delegate object makes the HMI skip the handler (car 2026-11-12)
bool created=false;
bmw::IPluginApp* create(bmw::IDispatcher& d,const char* name,const bmw::Bundle& p,const bmw::Bundle& c) {
    if(created)return 0;
    bmw::PluginApp* app=new bmw::PluginApp(d,bmw::BasicString<char>(name),p,c);
    g_panel.app=app;
    bmw::ActionDelegate onPage={&g_handlerObject,&pageFocus};
    app->addHandler(kPage,kFocus,onPage);
    g_dtc.app=app;g_created=mono_s();
    bmw::ActionDelegate onRead={&g_handlerObject,&dtcReadFocus},onAsk={&g_handlerObject,&dtcAskFocus},
                        onClear={&g_handlerObject,&dtcClearFocus};
    app->addHandler(kDtcRead,kFocus,onRead);
    app->addHandler(kDtcAsk,kFocus,onAsk);
    app->addHandler(kDtcClear,kFocus,onClear);
    for(unsigned i=0;i<kDtcLines;++i){
        bmw::ActionDelegate onDetail={const_cast<unsigned*>(&kDetailIndex[i]),&detailFocus};
        app->addHandler(kDetailState+i,kFocus,onDetail);
    }
    app->start();
    g_cds.app=app;app->post(&g_cds,3000);
    if(access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/cds.probe",F_OK)==0){g_probe.app=app;app->post(&g_probe,4000);}
    created=true;
    plog("Car Panel created");
    return reinterpret_cast<bmw::IPluginApp*>(app);
}
void destroy(bmw::IPluginApp* p) {
    if(!created)return;g_probe.app=0;g_dtc.app=0;
    g_panel.app=0;g_panel.focused=false;g_cds.app=0;
    delete reinterpret_cast<bmw::PluginApp*>(p);
    created=false;
}
}
typedef char InfoSize[(sizeof(PluginAppInfo)==20)?1:-1];
extern "C" { PluginAppInfo pluginAppInfo={1,0,"NbtCarPanel","NBT-Project",create,destroy}; }
