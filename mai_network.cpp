#include "mai_network.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include "config.h"
#include "system.h"

MaiNetwork network;


// ========================================================
// NETWORK BEGIN
// ========================================================

void MaiNetwork::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("NETWORK");
    Serial.println("====================");


    // ----------------------------------------------------
    // AP + STA
    // ----------------------------------------------------

    WiFi.mode(WIFI_AP_STA);
    WiFi.setHostname(MAI_HOSTNAME);
    WiFi.setAutoReconnect(true);


    // ----------------------------------------------------
    // MAI HOTSPOT (credentials come from secrets.h)
    // ----------------------------------------------------

    bool apOk;

    if (strlen(AP_PASSWORD) >= 8)
    {
        apOk = WiFi.softAP(AP_SSID, AP_PASSWORD);
    }
    else
    {
        Serial.println("AP password missing or shorter than 8: open hotspot");
        apOk = WiFi.softAP(AP_SSID);
    }

    if (apOk)
    {
        Serial.println("HOTSPOT READY");

        Serial.print("AP SSID: ");
        Serial.println(AP_SSID);

        Serial.print("AP IP: ");
        Serial.println(WiFi.softAPIP());
    }
    else
    {
        Serial.println("HOTSPOT FAILED");
    }


    // ----------------------------------------------------
    // CONNECT TO NORMAL WIFI
    // ----------------------------------------------------

    if (strlen(WIFI_SSID) == 0)
    {
        Serial.println("No WIFI_SSID in secrets.h: hotspot only");
        Serial.println();
        return;
    }

    Serial.println("Connecting...");

    WiFi.begin(
        WIFI_SSID,
        WIFI_PASSWORD
    );

    unsigned long startTime = millis();

    while(
        WiFi.status() != WL_CONNECTED &&
        millis() - startTime < 15000
    )
    {
        delay(500);

        Serial.print(".");
    }

    Serial.println();

    if(WiFi.status() == WL_CONNECTED)
    {
        Serial.println("WIFI CONNECTED");

        Serial.print("SSID: ");
        Serial.println(WiFi.SSID());

        Serial.print("IP: ");
        Serial.println(WiFi.localIP());

        Serial.print("RSSI: ");
        Serial.print(WiFi.RSSI());
        Serial.println(" dBm");

        startMDNS();

        systemInfo.ntpBegin();
    }
    else
    {
        Serial.println("WIFI FAILED");

        Serial.println("HOTSPOT MODE ONLY (will keep retrying)");
    }

    Serial.println();
}


// ========================================================
// mDNS: http://mai-core.local
// ========================================================

void MaiNetwork::startMDNS()
{
    if (mdnsStarted)
    {
        return;
    }

    if (MDNS.begin(MAI_HOSTNAME))
    {
        MDNS.addService("http", "tcp", 80);
        mdnsStarted = true;

        Serial.print("mDNS: http://");
        Serial.print(MAI_HOSTNAME);
        Serial.println(".local");
    }
    else
    {
        Serial.println("mDNS FAILED");
    }
}


// ========================================================
// UPDATE (reconnect + mDNS)
// ========================================================

void MaiNetwork::update()
{
    static unsigned long lastOk = 0;
    static unsigned long lastTry = 0;

    unsigned long now = millis();

    if (WiFi.status() == WL_CONNECTED)
    {
        lastOk = now;
        startMDNS();
        return;
    }

    if (strlen(WIFI_SSID) == 0)
    {
        return;
    }

    // not connected: try again every 30 seconds
    if (now - lastOk > 30000UL && now - lastTry > 30000UL)
    {
        lastTry = now;
        Serial.println("WiFi: reconnecting...");
        WiFi.reconnect();
    }
}


// ========================================================
// GETTERS
// ========================================================

bool MaiNetwork::connected()
{
    return WiFi.status() == WL_CONNECTED;
}

String MaiNetwork::getSSID()
{
    if(WiFi.status() == WL_CONNECTED)
    {
        return WiFi.SSID();
    }

    return "Not Connected";
}

String MaiNetwork::getIP()
{
    if(WiFi.status() == WL_CONNECTED)
    {
        return WiFi.localIP().toString();
    }

    return "Not Connected";
}

int MaiNetwork::getRSSI()
{
    if(WiFi.status() == WL_CONNECTED)
    {
        return WiFi.RSSI();
    }

    return 0;
}

String MaiNetwork::getMAC()
{
    return WiFi.macAddress();
}

String MaiNetwork::getAPIP()
{
    return WiFi.softAPIP().toString();
}

int MaiNetwork::getAPClients()
{
    return WiFi.softAPgetStationNum();
}

String MaiNetwork::getHostname()
{
    return String(MAI_HOSTNAME) + ".local";
}
