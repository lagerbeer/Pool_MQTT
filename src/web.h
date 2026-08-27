// ====================== WEB DASHBOARD (PROGMEM) ======================
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>

AsyncWebServer server(80);

// Paste your full HTML here (exactly as you posted)
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
... [YOUR ENTIRE HTML CODE FROM <!DOCTYPE html> ALL THE WAY TO </html> ] ...
</html>
)rawliteral";

// Optional: gzip it for ~40 % smaller flash usage (recommended)
// Use: gzip -9 -k index.html → then convert to .h with xxd or online tool
// const uint8_t index_html_gz[] PROGMEM = { 0x1f, 0x8b, ... };
// Then serve with: request->send_P(200, "text/html", index_html_gz, sizeof(index_html_gz), "gzip");