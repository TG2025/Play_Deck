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

// HTML for the configuration page
const char* configPageHTML = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
    <title>Spotify Controller Setup</title>
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <style>
        body {
            font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif;
            margin: 0;
            padding: 0;
            background-color: #FFFFFF;
            color: #000000;
            line-height: 1.6;
        }
        h1 {
            color: #000000;
            text-align: center;
            font-weight: 300;
            margin-top: 40px;
            margin-bottom: 30px;
            font-size: 28px;
        }
        .container {
            max-width: 500px;
            margin: 0 auto;
            background-color: #F5F5F5;
            padding: 30px;
            border-radius: 12px;
            box-shadow: 0 4px 20px rgba(0,0,0,0.1);
        }
        label {
            display: block;
            margin-top: 15px;
            margin-bottom: 8px;
            font-weight: 400;
            color: #333333;
            font-size: 14px;
        }
        input, select {
            width: 100%;
            padding: 12px;
            margin-bottom: 20px;
            border: 1px solid #CCCCCC;
            border-radius: 6px;
            background-color: #FFFFFF;
            color: #000000;
            box-sizing: border-box;
            font-size: 16px;
        }
        input:focus, select:focus {
            outline: none;
            border-color: #FF5500;
            box-shadow: 0 0 0 2px rgba(255,85,0,0.2);
        }
        button {
            background-color: #FF5500;
            color: white;
            border: none;
            padding: 14px 20px;
            border-radius: 6px;
            cursor: pointer;
            font-size: 16px;
            width: 100%;
            font-weight: 500;
            transition: background-color 0.2s;
        }
        button:hover {
            background-color: #FF7730;
        }
        .scan-btn {
            background-color: #666666;
            margin-bottom: 15px;
        }
        .scan-btn:hover {
            background-color: #888888;
        }
        .info {
            background-color: #F0F0F0;
            padding: 20px;
            border-radius: 6px;
            margin-top: 30px;
            font-size: 14px;
            border-left: 3px solid #FF5500;
        }
        .info p {
            margin-top: 0;
            color: #333333;
        }
        .info a {
            color: #FF5500;
            text-decoration: none;
        }
        .info a:hover {
            text-decoration: underline;
        }
        .loading {
            text-align: center;
            margin: 20px 0;
            display: none;
        }
        .spinner {
            border: 4px solid rgba(0, 0, 0, 0.1);
            border-left-color: #FF5500;
            border-radius: 50%;
            width: 30px;
            height: 30px;
            animation: spin 1s linear infinite;
            display: inline-block;
        }
        @keyframes spin {
            to { transform: rotate(360deg); }
        }
        ol {
            padding-left: 20px;
        }
        li {
            margin-bottom: 8px;
            color: #444444;
        }
    </style>
</head>
<body>
    <div class="container">
        <h1>Play Deck WiFi Setup</h1>
        <p style="text-align: center; color: #666; margin-bottom: 30px;">Step 1: Connect your Play Deck to WiFi</p>
        <form id="configForm" method="post" action="/configure">
            <div>
                <label for="wifiScan">WiFi Network</label>
                <button type="button" id="scanBtn" class="scan-btn">Scan for Networks</button>
                <select id="wifiScan" name="wifiSSID">
                    <option value="">Select a network...</option>
                </select>
            </div>
            
            <div>
                <label for="wifiPassword">WiFi Password</label>
                <input type="password" id="wifiPassword" name="wifiPassword" placeholder="Enter WiFi password">
            </div>
            
            <div class="loading" id="loading">
                <div class="spinner"></div>
                <p>Connecting to WiFi...</p>
            </div>
            
            <button type="submit">Connect to WiFi</button>
        </form>
        
        <div class="info">
            <p><strong>What happens next?</strong></p>
            <ol>
                <li>Your Play Deck will connect to the WiFi network</li>
                <li>The device display will show an <strong>IP address and QR code</strong></li>
                <li>You'll configure your Spotify credentials on the next page</li>
            </ol>
            <p style="margin-top: 20px; padding: 12px; background: #FFF3E0; border-left: 3px solid #FF9800; border-radius: 4px;">
                <strong>Tip:</strong> Make sure you're connected to the same WiFi network after configuration!
            </p>
        </div>
    </div>

    <script>
        document.getElementById('scanBtn').addEventListener('click', function() {
            this.disabled = true;
            this.textContent = 'Scanning...';
            
            fetch('/scan')
                .then(response => response.json())
                .then(data => {
                    const select = document.getElementById('wifiScan');
                    select.innerHTML = '<option value="">Select a network...</option>';
                    
                    data.networks.forEach(network => {
                        const option = document.createElement('option');
                        option.value = network.ssid;
                        option.textContent = network.ssid + ' (' + network.rssi + ' dBm)';
                        select.appendChild(option);
                    });
                    
                    this.disabled = false;
                    this.textContent = 'Scan for Networks';
                })
                .catch(error => {
                    console.error('Error scanning networks:', error);
                    this.disabled = false;
                    this.textContent = 'Scan for Networks';
                });
        });

        document.getElementById('configForm').addEventListener('submit', function(e) {
            // Show loading spinner
            document.getElementById('loading').style.display = 'block';
            
            // Form will be submitted normally, no need to prevent default
            // The page will be redirected after successful submission
        });
    </script>
</body>
</html>
)rawliteral";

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
    Serial.println("Starting soft AP with SSID: " + String(AP_SSID));
    bool apStarted = WiFi.softAP(AP_SSID, AP_PASSWORD, AP_CHANNEL, AP_HIDDEN, AP_MAX_CONNECTIONS);
    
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
        webServer.send(200, "text/html", configPageHTML);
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
    Serial.println("Connect to WiFi network: " + String(AP_SSID));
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
        json += WiFi.SSID(i);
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
    if (wifiSSID.length() == 0) {
        Serial.println("Error: WiFi SSID is required");
        webServer.send(400, "text/html", "<html><body><h1>Error</h1><p>WiFi SSID is required. <a href='/'>Go back</a></p></body></html>");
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
        webServer.send(500, "text/html", "<html><body><h1>Error</h1><p>Failed to save configuration. <a href='/'>Try again</a></p></body></html>");
        return;
    }
    
    // Set configuration as received
    configReceived = true;
    
    // Show success message with next steps
    String html = "<!DOCTYPE html>"
                  "<html>"
                  "<head>"
                  "<title>WiFi Connected</title>"
                  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                  "<style>"
                  "body {"
                  "  font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif;"
                  "  margin: 0;"
                  "  padding: 0;"
                  "  background-color: #FFFFFF;"
                  "  color: #000000;"
                  "  line-height: 1.6;"
                  "}"
                  "h1 {"
                  "  color: #000000;"
                  "  text-align: center;"
                  "  font-weight: 300;"
                  "  margin-top: 40px;"
                  "  margin-bottom: 30px;"
                  "  font-size: 28px;"
                  "}"
                  ".container {"
                  "  max-width: 500px;"
                  "  margin: 0 auto;"
                  "  background-color: #F5F5F5;"
                  "  padding: 30px;"
                  "  border-radius: 12px;"
                  "  box-shadow: 0 4px 20px rgba(0,0,0,0.1);"
                  "}"
                  "p {"
                  "  color: #333333;"
                  "  margin-bottom: 20px;"
                  "}"
                  "ol {"
                  "  padding-left: 20px;"
                  "}"
                  "li {"
                  "  margin-bottom: 12px;"
                  "  color: #444444;"
                  "}"
                  ".success-icon {"
                  "  text-align: center;"
                  "  font-size: 48px;"
                  "  margin: 20px 0;"
                  "  color: #FF5500;"
                  "}"
                  ".highlight {"
                  "  color: #FF5500;"
                  "  font-weight: 500;"
                  "}"
                  ".section {"
                  "  margin-top: 30px;"
                  "  padding-top: 20px;"
                  "  border-top: 1px solid #DDDDDD;"
                  "}"
                  "</style>"
                  "</head>"
                  "<body>"
                  "<div class=\"container\">"
                  "<h1>WiFi Connected!</h1>"
                  "<div class=\"success-icon\">OK</div>"
                  "<p>Your Play Deck is connecting to your WiFi network.</p>"
                  "<div class=\"section\">"
                  "<p><strong>What's happening now:</strong></p>"
                  "<ol>"
                  "<li>WiFi credentials saved</li>"
                  "<li>Device connecting to <span class=\"highlight\">" + wifiSSID + "</span></li>"
                  "<li>Starting web server...</li>"
                  "</ol>"
                  "</div>"
                  "<div class=\"section\">"
                  "<p><strong>Next steps:</strong></p>"
                  "<ol>"
                  "<li>Wait ~10 seconds for your device to connect</li>"
                  "<li>Check your device's display - it will show an <strong>IP address and QR code</strong></li>"
                  "<li>Either:"
                  "<ul style=\"margin-top: 10px; margin-bottom: 10px;\">"
                  "<li><strong>Scan the QR code</strong> with your phone camera (fastest!)</li>"
                  "<li><strong>OR</strong> type the IP address into your browser</li>"
                  "</ul>"
                  "</li>"
                  "<li>You'll enter your Spotify credentials on the next page</li>"
                  "</ol>"
                  "</div>"
                  "<div style=\"background: #E8F5E9; padding: 15px; border-radius: 6px; margin-top: 20px; border-left: 3px solid #4CAF50;\">"
                  "<p style=\"margin: 0; font-size: 14px;\"><strong>Tip:</strong> Make sure you're on the same WiFi network (<span class=\"highlight\">" + wifiSSID + "</span>) as your device!</p>"
                  "</div>"
                  "<p style=\"text-align: center; margin-top: 30px; color: #666;\">You can now close this page.</p>"
                  "</div>"
                  "</body>"
                  "</html>";
    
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
        webServer.send(400, "text/html", "<html><body><h1>Error</h1><p>No authorization code received. Please try again.</p></body></html>");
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
        String html = "<html><body>"
                      "<h1>Success!</h1>"
                      "<p>Spotify authorization successful!</p>"
                      "<p>Your device is now fully configured and ready to use.</p>"
                      "<p>You can close this page and start using your Spotify Controller.</p>"
                      "</body></html>";
        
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
        webServer.send(500, "text/html", "<html><body><h1>Error</h1><p>Failed to complete Spotify authorization. Please try again.</p></body></html>");
    }
}

// Get the AP SSID
String getAPSSID() {
    return String(AP_SSID);
} 