#ifndef MAI_NETWORK_H
#define MAI_NETWORK_H

#include <Arduino.h>
#include <WiFi.h>


class MaiNetwork
{

public:

    void begin();

    // call from loop(): reconnects Wi-Fi and starts mDNS when it is up
    void update();

    bool connected();

    String getSSID();

    String getIP();

    int getRSSI();

    String getMAC();

    String getAPIP();

    int getAPClients();

    String getHostname();       // "mai-core.local"

private:

    bool mdnsStarted = false;

    void startMDNS();

};


extern MaiNetwork network;

#endif
