/*
 * Access Point Server for Spotify Controller ESP32-S3
 * 
 * This file contains functions for creating a WiFi access point
 * and hosting a web server for device configuration.
 */

#include "ap_server.h"
#include <ArduinoJson.h>
#include "spotify_api.h"
#include "wifi_manager.h"
#include "ui_style.h"  // setup page look (firmware/common/setup_page.h)

// Forward declarations
void handleConfigurePost();
void handleCallbackPage();

// Global variables
ESPWebServer webServer(WEB_SERVER_PORT);
DNSServer dnsServer;
bool apModeActive = false;
unsigned long apStartTime = 0;
SpotifyConfig receivedConfig;
bool configReceived = false;
ConfigCompletedCallback onConfigCompleted = nullptr;
// Deferred teardown: stopAPMode() must NOT be called from inside handleClient().
// When the configure handler runs, it sets pendingStop with a future timestamp.
// handleAPClient() checks this flag after handleClient() returns.
static bool pendingStop = false;
static unsigned long stopAfterMs = 0;

static char apSSID[20] = "PlayDeck";
static char apPassword[10] = "";

// The WiFi form. The network list is filled in by /scan when the page opens; the name
// can also be typed (hidden networks).
static const char CONFIG_PAGE_BODY[] PROGMEM = R"HTML(
<h1>Connect your PlayDeck</h1><p>Pick the WiFi network your phone or computer uses.</p>
<form method="post" action="/configure">
<label>Network</label><select id="nets" onchange="document.getElementById('s').value=this.value">
<option value="">Looking for networks...</option></select>
<label>Network name</label><input id="s" name="wifiSSID" required maxlength="32">
<label>Password</label><input name="wifiPassword" type="password" maxlength="64">
<button type="submit">Save and connect</button></form>
<div class="note"><p><b>Next:</b> the PlayDeck joins your WiFi and shows a QR code for the Spotify login.</p></div>
<script>
fetch('/scan').then(function(r){return r.json()}).then(function(d){
var sel=document.getElementById('nets'),seen={};sel.innerHTML='<option value="">Choose a network...</option>';
d.networks.forEach(function(n){if(!n.ssid||seen[n.ssid])return;seen[n.ssid]=1;
var o=document.createElement('option');o.value=n.ssid;o.textContent=n.ssid;sel.appendChild(o);});
}).catch(function(){document.getElementById('nets').innerHTML='<option value="">Type the name below</option>';});
</script>)HTML";

static String setupPage(const String& body) {
    String html = FPSTR(SETUP_PAGE_HEAD);
    html += body;
    html += FPSTR(SETUP_PAGE_TAIL);
    return html;
}

static String messagePage(const char* title, const String& text) {
    return setupPage("<h1>" + String(title) + "</h1><p>" + text + "</p>");
}

static String jsonEscape(const String& in) {
    String out;
    for (size_t i = 0; i < in.length(); i++) {
        char c = in[i];
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if ((uint8_t)c < 0x20) out += ' ';
        else out += c;
    }
    return out;
}


// Start AP mode
bool startAPMode() {
    // Check if AP mode is already active
    if (apModeActive) {
        Serial.println("AP mode is already active");
        return true;
    }
    
    Serial.println("Starting AP mode...");
    
    // Disconnect from any existing WiFi
    WiFi.disconnect(true);
    delay(500); // Give it time to disconnect
    
    // Set WiFi mode to AP+STA for better connectivity
    Serial.println("Setting WiFi mode to AP+STA...");
    WiFi.mode(WIFI_AP_STA);
    delay(1000); // Give it more time to apply the mode change
    
    // Print current mode
    Serial.println("Current WiFi mode: " + getWiFiModeString());
    
    // Configure AP
    uint8_t mac[6];
    WiFi.macAddress(mac);
    setupMakeHotspot(apSSID, sizeof(apSSID), apPassword, mac);
    Serial.println("Starting soft AP with SSID: " + String(apSSID));
    bool apStarted = WiFi.softAP(apSSID, apPassword, AP_CHANNEL, AP_HIDDEN, AP_MAX_CONNECTIONS);
    
    if (!apStarted) {
        Serial.println("Failed to start AP");
        return false;
    }
    
    // Wait for AP to start
    delay(500);
    
    // Get AP IP address
    IPAddress apIP = WiFi.softAPIP();
    Serial.print("AP IP address: ");
    Serial.println(apIP);
    
    // Print all IP addresses
    printAllIPAddresses();
    
    // Start DNS server for captive portal
    Serial.println("Starting DNS server for captive portal...");
    dnsServer.start(DNS_PORT, "*", apIP);
    
    // Set up web server routes
    Serial.println("Setting up web server routes...");
    webServer.on("/", HTTP_GET, []() {
        Serial.println("Root route accessed");
        webServer.send(200, "text/html", setupPage(FPSTR(CONFIG_PAGE_BODY)));
    });
    
    webServer.on("/scan", HTTP_GET, []() {
        Serial.println("Scan route accessed");
        scanNetworks();
    });
    
    webServer.on("/configure", HTTP_POST, handleConfigurePost);
    
    // Add callback route handler
    webServer.on("/callback", HTTP_GET, handleCallbackPage);
    
    // Handle captive portal requests
    webServer.onNotFound([]() {
        Serial.println("Unknown route accessed: " + webServer.uri());
        webServer.sendHeader("Location", "http://" + WiFi.softAPIP().toString(), true);
        webServer.send(302, "text/plain", "");
    });
    
    // Start web server
    Serial.println("Starting web server...");
    webServer.begin();
    
    // Set AP mode as active
    apModeActive = true;
    apStartTime = millis();
    configReceived = false;
    
    Serial.println("AP mode started successfully");
    Serial.println("Connect to WiFi network: " + String(apSSID) + " (password on the screen)");
    Serial.println("Then navigate to: http://" + apIP.toString());
    
    return true;
}

// Stop AP mode
void stopAPMode() {
    if (!apModeActive) {
        Serial.println("AP mode is not active, nothing to stop");
        return;
    }
    
    Serial.println("Stopping AP mode...");
    
    // Stop web server
    Serial.println("Stopping web server...");
    webServer.stop();
    
    // Stop DNS server
    Serial.println("Stopping DNS server...");
    dnsServer.stop();
    
    // Disable AP mode
    Serial.println("Disabling soft AP...");
    WiFi.softAPdisconnect(true);
    delay(500); // Give it time to disconnect
    
    apModeActive = false;
    Serial.println("AP mode stopped successfully");
}

// Check if AP mode is active
bool isAPModeActive() {
    return apModeActive;
}

// Handle AP client requests
void handleAPClient() {
    if (!apModeActive) {
        return;
    }
    
    // Process DNS requests
    dnsServer.processNextRequest();
    
    // Handle web server requests
    webServer.handleClient();

    // Deferred teardown: now that handleClient() has returned it is safe to stop.
    if (pendingStop && millis() >= stopAfterMs) {
        pendingStop = false;
        Serial.println("Stopping AP mode before transitioning...");
        stopAPMode();
        delay(500);
        if (onConfigCompleted != nullptr) {
            Serial.println("Calling configuration completed callback");
            onConfigCompleted(receivedConfig);
        } else {
            Serial.println("No configuration completed callback set");
        }
        return;
    }

    // Print debug information every 10 seconds
    static unsigned long lastDebugTime = 0;
    if (millis() - lastDebugTime > 10000) {
        Serial.println("\n=== AP Mode Status ===");
        Serial.println("AP mode active for: " + String((millis() - apStartTime) / 1000) + " seconds");
        Serial.println("Connected stations: " + String(WiFi.softAPgetStationNum()));
        Serial.println("AP IP address: " + WiFi.softAPIP().toString());
        Serial.println("Current WiFi mode: " + getWiFiModeString());
        Serial.println("======================\n");
        lastDebugTime = millis();
    }
    
    // Check for timeout
    if (millis() - apStartTime > AP_TIMEOUT && !configReceived) {
        Serial.println("AP mode timeout after " + String(AP_TIMEOUT / 1000) + " seconds");
        stopAPMode();
    }
}

// Check if configuration has been received
bool configurationReceived() {
    return configReceived;
}

// Scan for WiFi networks and return as JSON
void scanNetworks() {
    Serial.println("Scanning for WiFi networks...");
    
    int numNetworks = WiFi.scanNetworks();
    
    String json = "{\"networks\":[";
    
    for (int i = 0; i < numNetworks; i++) {
        if (i > 0) {
            json += ",";
        }
        
        json += "{\"ssid\":\"";
        json += jsonEscape(WiFi.SSID(i));
        json += "\",\"rssi\":";
        json += WiFi.RSSI(i);
        json += "}";
    }
    
    json += "]}";
    
    webServer.send(200, "application/json", json);
    
    // Free memory
    WiFi.scanDelete();
}

// Function to print free heap memory
void printFreeHeap() {
    Serial.print("Free heap: ");
    Serial.print(ESP.getFreeHeap());
    Serial.print(" bytes, Largest free block: ");
    Serial.print(ESP.getMaxAllocHeap());
    Serial.println(" bytes");
}

// Handle configuration form submission
void handleConfigurePost() {
    Serial.println("Received configuration form submission");
    printFreeHeap();
    
    // Extract form data (WiFi only now)
    String wifiSSID = webServer.arg("wifiSSID");
    String wifiPassword = webServer.arg("wifiPassword");
    
    Serial.println("Received form data:");
    Serial.print("WiFi SSID: ");
    Serial.println(wifiSSID);
    Serial.print("WiFi Password length: ");
    Serial.println(wifiPassword.length());
    
    // Validate form data (only WiFi required)
    wifiSSID.trim();
    if (wifiSSID.length() == 0 || wifiSSID.length() > 32 || wifiPassword.length() > 64) {
        Serial.println("Error: WiFi SSID is required");
        webServer.send(400, "text/html", messagePage("Network name missing", "<a href='/'>Go back</a> and choose or type your WiFi network."));
        return;
    }
    
    // Set configuration values (WiFi only, Spotify will be configured later)
    receivedConfig.isConfigured = false; // Not fully configured yet (no Spotify)
    receivedConfig.wifiSSID = wifiSSID;
    receivedConfig.wifiPassword = wifiPassword;
    receivedConfig.spotifyClientId = ""; // Will be set on local network page
    receivedConfig.spotifyClientSecret = ""; // Will be set on local network page
    receivedConfig.spotifyRefreshToken = ""; // Will be set during Spotify authentication
    receivedConfig.spotifyAccessToken = "";
    receivedConfig.tokenExpiresAt = 0;
    
    printFreeHeap();
    
    // Save configuration
    Serial.println("Saving WiFi configuration...");
    bool saveResult = saveConfig(receivedConfig);
    printFreeHeap();
    
    if (!saveResult) {
        Serial.println("Error: Failed to save configuration");
        webServer.send(500, "text/html", messagePage("Couldn't save", "The PlayDeck could not store the network. <a href='/'>Try again</a>."));
        return;
    }
    
    // Set configuration as received
    configReceived = true;
    
    // Saved: what happens next
    String html = setupPage(
        "<h1>Saved</h1><p>The PlayDeck is connecting to <b>" + setupHtmlEscape(wifiSSID) + "</b>. "
        "You can close this page and rejoin your usual network.</p>"
        "<div class=\"note\"><p><b>Next: Spotify login</b></p><ol>"
        "<li>In about 10 seconds the PlayDeck's screen shows a QR code.</li>"
        "<li>Scan it, or type the address shown next to it, from a phone or computer on the same WiFi.</li>"
        "<li>Enter your Spotify details on that page.</li></ol></div>"
        "<p>If the screen returns to WiFi setup, the password was probably wrong: join the hotspot and try again.</p>");

    webServer.send(200, "text/html", html);
    
    Serial.println("Configuration saved successfully");

    // Defer teardown: cannot call stopAPMode() from inside webServer.handleClient().
    // handleAPClient() will check pendingStop after handleClient() returns.
    Serial.println("Scheduling AP mode stop after response is delivered...");
    pendingStop = true;
    stopAfterMs = millis() + 2000; // 2 s for browser to receive the response
}

// Set callback for when configuration is complete
void setConfigCompletedCallback(ConfigCompletedCallback callback) {
    onConfigCompleted = callback;
}

// Handle Spotify callback
void handleCallbackPage() {
    Serial.println("\n--- Spotify Callback Handler ---");
    Serial.println("Request URI: " + webServer.uri());
    
    // Print all arguments
    for (int i = 0; i < webServer.args(); i++) {
        Serial.println("Arg " + String(i) + ": " + webServer.argName(i) + ": " + webServer.arg(i));
    }
    
    // Check if we received an authorization code
    if (webServer.arg("code") == "") {
        Serial.println("Error: No authorization code received");
        webServer.send(400, "text/html", messagePage("Something went wrong", "No authorization code received. Please try again."));
        return;
    }
    
    // Get the authorization code
    String authCode = webServer.arg("code");
    Serial.print("Received Spotify authorization code: ");
    Serial.println(authCode);
    
    // Exchange the authorization code for tokens
    bool success = exchangeAuthCodeForTokens(authCode);
    
    if (success) {
        Serial.println("Successfully exchanged authorization code for tokens");
        
        // Send success response without reboot message
        String html = messagePage("All set", "Spotify is connected. You can close this page and start using your PlayDeck.");

        webServer.send(200, "text/html", html);
        
        // Set the authenticated flag (assuming we have access to this variable)
        spotifyAuthenticated = true;
        Serial.println("Spotify authentication complete, device is ready to use");
        
        // Stop AP mode after a short delay to allow the response to be sent
        Serial.println("Stopping AP mode...");
        delay(1000);
        stopAPMode();
    } else {
        Serial.println("Failed to exchange authorization code for tokens");
        webServer.send(500, "text/html", messagePage("Something went wrong", "Spotify authorization could not be completed. Please try again."));
    }
}

// Get the AP SSID
String getAPSSID() {
    return String(apSSID);
}

// Get the AP password (shown on the setup screen)
String getAPPassword() {
    return String(apPassword);
} 