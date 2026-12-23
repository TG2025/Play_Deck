/*
 * Spotify API handling for Spotify Controller ESP32-S3
 * 
 * This file contains all the Spotify API-related functions and definitions
 * for the Spotify Controller project.
 */

#ifndef SPOTIFY_API_H
#define SPOTIFY_API_H

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
// Must be defined before including ESPWebServerSecure.hpp to override the 20 s default
#define HTTPS_CONNECTION_TIMEOUT 3000
#include <ESPWebServerSecure.hpp>

// Debug mode flag
#define DEBUG_MODE false

// Spotify API credentials
extern const char* clientId;
extern const char* clientSecret;
extern const char* redirectUri;

// Global variables
extern bool spotifyAuthenticated;
extern ESPWebServerSecure* authServer;

// Spotify playback state structure
// Members carry defaults: instances are stack-allocated in the polling task
// and copied wholesale into sharedPlaybackState, so uninitialized fields
// would otherwise leak garbage into the UI.
struct SpotifyPlaybackState {
  String title;           // Track title
  String artist;          // Artist name
  String trackId;         // Unique track identifier
  String itemUri;         // Full Spotify URI (spotify:track:..., spotify:episode:...) — empty for ads/local files
  int progressMs = 0;     // Current playback position in milliseconds
  int durationMs = 0;     // Total track duration in milliseconds
  bool isPlaying = false; // Whether playback is currently active
  bool isLiked = false;   // Whether the track is liked/saved
  int volumePercent = 50; // Current volume level (0-100)
  String coverArtUrl;     // URL of the cover art image
  bool hasCoverArt = false; // Whether cover art is available
};

// Function prototypes
void setupSpotifyAuth();
bool exchangeAuthCodeForTokens(String authCode);
bool refreshSpotifyToken();
bool isAccessTokenExpired();
String urlEncode(String str);
void sendSpotifyCommand(String command);
// Direct single-request commands (no pre-GET). Intent comes from the locally
// tracked playback state; the periodic poll corrects any drift.
bool sendSpotifyPlayPause(bool play);
bool sendSpotifyVolume(int volumePercent);
// Rate-limit (429) gate state — set automatically when Spotify returns 429,
// honored by all polling functions. UI can show a countdown.
bool spotifyRateLimited();
int spotifyRateLimitSecondsLeft();
// Consecutive failed background auth retries (reset on success).
int spotifyAuthFailCount();
// Clear per-track caches (liked status, cover art) and the account status
// below — call on account switch.
void resetPlaybackCaches();
// Fetch the active account's Spotify profile (GET /v1/me): fills `out` with the
// display name and records name and subscription for spotifyAccountName() /
// spotifyAccountProduct(). True on success.
bool fetchSpotifyDisplayName(String& out);

// Account problems Spotify reported that the user has to fix (not transient
// errors). Set from API responses, cleared once the cause is gone.
enum SpotifyAccountIssue {
  ACCOUNT_OK = 0,
  ACCOUNT_PREMIUM_REQUIRED, // logged-in account is not Premium (player commands 403)
  ACCOUNT_NOT_ALLOWED,      // account not the app owner and not in User Management (all calls 403)
  ACCOUNT_LOGIN_EXPIRED     // refresh token expired or revoked (invalid_grant): log in again
};
SpotifyAccountIssue spotifyAccountIssue();
// Logged-in account's display name and subscription ("premium", "free", ...);
// empty when unknown. Copies, safe to call from either core.
String spotifyAccountName();
String spotifyAccountProduct();
// Save (likeIt=true) or remove (likeIt=false) the given Spotify URI from the user's library.
// Returns true on 2xx, false otherwise. itemUri must be a fully qualified URI like
// "spotify:track:..." or "spotify:episode:...".
bool sendSpotifyLikeForUri(const String& itemUri, bool likeIt);
bool startTestServer();
void checkNetworkAccessibility();
bool getCurrentPlaybackInfo(SpotifyPlaybackState& state);
bool checkIfTrackIsLiked(const String& trackId, const String& accessToken);
bool downloadCoverArtToSPIFFS(const String& url, const char* filename);
String getAvailableDevice(const String& accessToken);
bool transferPlayback(const String& deviceId, const String& accessToken);

// Commands
#define SPOTIFY_CMD_PLAY_PAUSE "play-pause"
#define SPOTIFY_CMD_PREVIOUS "previous"
#define SPOTIFY_CMD_NEXT "next"
#define SPOTIFY_CMD_LIKE "like"
#define SPOTIFY_CMD_VOLUME_UP "volume-up"
#define SPOTIFY_CMD_VOLUME_DOWN "volume-down"

#endif // SPOTIFY_API_H