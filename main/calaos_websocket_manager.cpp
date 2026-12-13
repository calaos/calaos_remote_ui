#include "calaos_websocket_manager.h"
#include "hmac_authenticator.h"
#include "provisioning_manager.h"
#include "app_dispatcher.h"
#include "logging.h"
#include "protocol_json.h"
#include "board_config.h"
#include "version.h"
#include "../hal/hal.h"
#include "../hal/calaos_config/device_config.h"
#include "../hal/external_ram.h"
#include <nlohmann/json.hpp>
#include <sstream>

using json = nlohmann::json;
namespace wire = CalaosProtocol::wire;

static const char* TAG = "ws.mgr";

// At file scope: a function-local static takes a FreeRTOS-backed guard on the
// first message, when internal RAM may be short.
static const json emptyData = json::object();

// Global WebSocket manager instance
CalaosWebSocketManager* g_wsManager = nullptr;

// HTTP status codes for authentication failures
static const int HTTP_BAD_REQUEST = 400;
static const int HTTP_UNAUTHORIZED = 401;
static const int HTTP_FORBIDDEN = 403;
static const int HTTP_TOO_MANY_REQUESTS = 429;

// WebSocket close codes for authentication failures (custom codes from server)
static const int WS_CLOSE_UNAUTHORIZED = 4001;
static const int WS_CLOSE_FORBIDDEN = 4003;

// Helper function to parse authentication error from JSON response
// Server returns: {"error": "invalid_token", "status": "authentication_failed"}
static WebSocketAuthErrorType parseAuthErrorType(const std::string& errorString)
{
    if (errorString == "invalid_token")
        return WebSocketAuthErrorType::InvalidToken;
    if (errorString == "invalid_hmac")
        return WebSocketAuthErrorType::InvalidHmac;
    if (errorString == "invalid_timestamp")
        return WebSocketAuthErrorType::InvalidTimestamp;
    if (errorString == "invalid_nonce")
        return WebSocketAuthErrorType::InvalidNonce;
    if (errorString == "missing_headers")
        return WebSocketAuthErrorType::MissingHeaders;
    if (errorString == "rate_limited")
        return WebSocketAuthErrorType::RateLimited;
    return WebSocketAuthErrorType::Unknown;
}

// Helper function to quickly check if a string looks like JSON
// This avoids expensive JSON parsing for obvious non-JSON strings
static bool looksLikeJson(const std::string& str)
{
    if (str.empty())
        return false;

    // Find first non-whitespace character
    size_t pos = str.find_first_not_of(" \t\n\r");
    if (pos == std::string::npos)
        return false;

    // JSON objects start with { and JSON arrays start with [
    char first = str[pos];
    return first == '{' || first == '[';
}

// Helper function to parse JSON error response body
// Returns true if successfully parsed, false otherwise
static bool parseAuthErrorResponse(const std::string& responseBody, std::string& errorString, std::string& status)
{
    // Quick check to avoid expensive JSON parsing for obvious non-JSON strings
    if (!looksLikeJson(responseBody))
    {
        return false;
    }

    try
    {
        json j = json::parse(responseBody);
        errorString = j.value("error", "");
        status = j.value("status", "");
        return !errorString.empty();
    }
    catch (const std::exception& e)
    {
        ESP_LOGD(TAG, "Failed to parse error response as JSON: %s", e.what());
        return false;
    }
}

CalaosWebSocketManager::CalaosWebSocketManager():
    currentState_(WebSocketState::DISCONNECTED),
    isConnecting_(false),
    consecutiveHandshakeErrors_(0)
{
}

CalaosWebSocketManager::~CalaosWebSocketManager()
{
    disconnect();
}

bool CalaosWebSocketManager::connect()
{
    if (isConnected() || isConnecting_)
    {
        ESP_LOGW(TAG, "Already connected or connecting");
        return false;
    }

    // Check if NTP time is synchronized (required for HMAC authentication)
    if (!HAL::getInstance().getSystem().isTimeSynced())
    {
        ESP_LOGW(TAG, "Cannot connect: NTP time not synchronized (HMAC timestamps will be invalid)");
        return false;
    }

    // Ensure CalaosNet is initialized before using WebSocket client
    if (!CalaosNet::instance().isInitialized())
    {
        ESP_LOGI(TAG, "Initializing CalaosNet for WebSocket connection");
        NetworkResult result = CalaosNet::instance().init();
        if (result != NetworkResult::OK)
        {
            ESP_LOGE(TAG, "Failed to initialize CalaosNet: %d", static_cast<int>(result));
            return false;
        }
    }

    ProvisioningManager& provMgr = getProvisioningManager();
    if (!provMgr.isProvisioned())
    {
        ESP_LOGE(TAG, "Cannot connect: device not provisioned");
        return false;
    }

    // Determine server host, port and SSL from DeviceConfig (priority) or provisioning manager
    std::string serverHost;
    uint16_t serverPort = CalaosProtocol::WS_PORT;
    bool serverSsl = false;

    auto& devCfg = DeviceConfig::getInstance();
    if (devCfg.isLoaded() && devCfg.hasServerHost())
    {
        serverHost = devCfg.getServerHost();
        serverPort = devCfg.getServerPort();
        serverSsl = devCfg.getServerSsl();
    }
    else
    {
        serverHost = provMgr.getServerUrl();
    }

    if (serverHost.empty())
    {
        ESP_LOGE(TAG, "Cannot connect: empty server URL");
        return false;
    }

    // Build WebSocket URL
    std::string wsUrl = buildWebSocketUrl(serverHost, serverPort, serverSsl);
    ESP_LOGI(TAG, "Connecting to WebSocket: %s", wsUrl.c_str());

    // Build authentication headers
    auto headers = buildAuthHeaders();

    // Reset handshake error counter for new connection attempt
    consecutiveHandshakeErrors_ = 0;

    // Get WebSocket client and ensure auto-reconnect is enabled for fresh connections
    WebSocketClient& wsClient = CalaosNet::instance().webSocketClient();
    wsClient.setAutoReconnect(true);

    // Configure WebSocket client
    WebSocketConfig config;
    config.url = wsUrl;
    config.headers = headers;
    config.connect_timeout_ms = 30000;
    config.ping_interval_ms = 30000;
    config.pong_timeout_ms = 10000;
    config.verify_ssl = false;  // TODO: Support SSL verification
    config.auto_reconnect = true;
    config.reconnect_delay_ms = 5000;
    config.max_reconnect_attempts = 5;

    // Set callbacks
    wsClient.setMessageCallback([this](const WebSocketMessage& msg)
    {
        onMessage(msg);
    });

    wsClient.setStateCallback([this](WebSocketState state)
    {
        onStateChanged(state);
    });

    wsClient.setCloseCallback([this](WebSocketCloseReason reason, const std::string& message)
    {
        onClose(static_cast<int>(reason), message);
    });

    wsClient.setErrorCallback([this](NetworkResult error, const std::string& message)
    {
        onError(error, message);
    });

    // Set reconnect config callback to regenerate auth headers on each reconnection
    // This ensures fresh nonce/timestamp are used, avoiding "nonce reuse" errors
    wsClient.setReconnectConfigCallback([this, config]() -> WebSocketConfig
    {
        WebSocketConfig freshConfig = config;
        freshConfig.headers = buildAuthHeaders();  // Regenerate nonce/timestamp/HMAC
        ESP_LOGD(TAG, "Regenerated auth headers for reconnection");
        return freshConfig;
    });

    // Dispatch connecting event
    isConnecting_ = true;
    AppDispatcher::getInstance().dispatch(AppEvent(AppEventType::WebSocketConnecting));

    // Initiate connection
    NetworkResult result = wsClient.connect(config);
    if (result != NetworkResult::OK)
    {
        ESP_LOGE(TAG, "Failed to initiate connection: %d", static_cast<int>(result));
        isConnecting_ = false;
        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::WebSocketError,
                    WebSocketErrorData{"Failed to initiate connection"})
        );
        return false;
    }

    return true;
}

void CalaosWebSocketManager::disconnect()
{
    WebSocketClient& wsClient = CalaosNet::instance().webSocketClient();
    wsClient.disconnect();
    currentState_ = WebSocketState::DISCONNECTED;
    isConnecting_ = false;
}

bool CalaosWebSocketManager::isConnected() const
{
    return currentState_ == WebSocketState::CONNECTED;
}

bool CalaosWebSocketManager::isConnecting() const
{
    return isConnecting_;
}

namespace
{
constexpr const char* kDeviceCommandMsgIdPrefix = "ui_cmd:";
}

std::string CalaosWebSocketManager::buildSetStateMessage(const std::string& io_id, const std::string& value,
                                                         const std::string& msg_id)
{
    json j;
    j["msg"] = CalaosProtocol::MSG_SET_STATE;
    // The server only answers a set_state that carries a msg_id
    if (!msg_id.empty())
        j["msg_id"] = msg_id;
    j["data"]["id"] = io_id;
    j["data"]["value"] = value;
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string CalaosWebSocketManager::deviceCommandMsgId(const std::string& io_id)
{
    return kDeviceCommandMsgIdPrefix + io_id;
}

std::optional<std::string> CalaosWebSocketManager::refusedDeviceCommand(const json& message)
{
    const json* msgId = wire::find(message, "msg_id");
    if (!msgId || !msgId->is_string())
        return std::nullopt;

    const std::string& id = msgId->get_ref<const std::string&>();
    const std::string prefix = kDeviceCommandMsgIdPrefix;
    if (id.size() <= prefix.size() || id.compare(0, prefix.size(), prefix) != 0)
        return std::nullopt;

    const json* data = wire::find(message, "data");
    const json* success = data ? wire::find(*data, "success") : nullptr;
    if (!success)
        return std::nullopt;

    // The server sends "true"/"false" strings; a real boolean is read the same way
    const bool refused = (success->is_string() && success->get_ref<const std::string&>() == "false") ||
                         (success->is_boolean() && !success->get<bool>());
    if (!refused)
        return std::nullopt;

    return id.substr(prefix.size());
}

std::optional<std::string> CalaosWebSocketManager::buildDeviceCommandMessage(const std::string& io_id,
                                                                            const json& command)
{
    // The server reads a JSON object in the value as a partial update of the device;
    // anything else would be taken for a plain mode string.
    if (io_id.empty() || !command.is_object() || command.empty())
        return std::nullopt;

    return buildSetStateMessage(io_id,
        command.dump(-1, ' ', false, json::error_handler_t::replace), deviceCommandMsgId(io_id));
}

std::optional<std::string> CalaosWebSocketManager::buildDeviceModeMessage(const std::string& io_id,
                                                                         const std::string& mode)
{
    // A value starting with '{' would be read as a JSON partial update
    if (io_id.empty() || mode.empty() || mode.front() == '{')
        return std::nullopt;

    return buildSetStateMessage(io_id, mode, deviceCommandMsgId(io_id));
}

bool CalaosWebSocketManager::sendMessage(const std::string& message)
{
    if (!isConnected())
    {
        ESP_LOGW(TAG, "Cannot send IO state: not connected");
        return false;
    }

    ESP_LOGD(TAG, "Sending IO state: %s", message.c_str());

    if (sendSink_)
        return sendSink_(message);

    WebSocketClient& wsClient = CalaosNet::instance().webSocketClient();
    return wsClient.sendJson(message) == NetworkResult::OK;
}

bool CalaosWebSocketManager::setIoState(const std::string& io_id, const std::string& state)
{
    try
    {
        return sendMessage(buildSetStateMessage(io_id, state));
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Failed to build set_state message: %s", e.what());
        return false;
    }
}

bool CalaosWebSocketManager::sendDeviceCommand(const std::string& io_id, const json& command)
{
    try
    {
        auto message = buildDeviceCommandMessage(io_id, command);
        if (!message)
        {
            ESP_LOGW(TAG, "Refusing device command: needs an io id and a non-empty JSON object");
            return false;
        }

        return sendMessage(*message);
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Failed to build device command: %s", e.what());
        return false;
    }
}

bool CalaosWebSocketManager::sendDeviceMode(const std::string& io_id, const std::string& mode)
{
    try
    {
        auto message = buildDeviceModeMessage(io_id, mode);
        if (!message)
        {
            ESP_LOGW(TAG, "Refusing device mode: needs an io id and a plain mode");
            return false;
        }

        return sendMessage(*message);
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Failed to build device mode: %s", e.what());
        return false;
    }
}

bool CalaosWebSocketManager::requestConfig()
{
    if (!isConnected())
    {
        ESP_LOGW(TAG, "Cannot request config: not connected");
        return false;
    }

    try
    {
        json j;
        j["msg"] = CalaosProtocol::MSG_GET_CONFIG;

        std::string message = j.dump();
        ESP_LOGD(TAG, "Requesting config");

        WebSocketClient& wsClient = CalaosNet::instance().webSocketClient();
        NetworkResult result = wsClient.sendJson(message);

        return result == NetworkResult::OK;
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Failed to build get_config message: %s", e.what());
        return false;
    }
}

bool CalaosWebSocketManager::sendRelayState(int relay, bool state)
{
    if (!isConnected())
    {
        ESP_LOGW(TAG, "Cannot send relay state: not connected");
        return false;
    }

    try
    {
        json j;
        j["msg"] = CalaosProtocol::MSG_RELAY_STATE;
        j["data"]["relay"] = relay;
        j["data"]["state"] = state;

        std::string message = j.dump();
        ESP_LOGD(TAG, "Sending relay state: %s", message.c_str());

        WebSocketClient& wsClient = CalaosNet::instance().webSocketClient();
        NetworkResult result = wsClient.sendJson(message);

        return result == NetworkResult::OK;
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Failed to build relay_state message: %s", e.what());
        return false;
    }
}

std::string CalaosWebSocketManager::buildWebSocketUrl(const std::string& serverUrl, uint16_t port, bool ssl)
{
    std::ostringstream oss;
    oss << (ssl ? "wss://" : "ws://") << serverUrl << ":" << port << CalaosProtocol::WS_ENDPOINT;
    return oss.str();
}

std::map<std::string, std::string> CalaosWebSocketManager::buildAuthHeaders()
{
    ProvisioningManager& provMgr = getProvisioningManager();

    std::string authToken = provMgr.getAuthToken();
    std::string deviceSecret = provMgr.getDeviceSecret();

    // Generate timestamp and nonce
    uint64_t timestamp = HMACAuthenticator::getTimestamp();
    std::string nonce = HMACAuthenticator::generateNonce();

    // Compute HMAC: HMAC-SHA256(device_secret, auth_token + ":" + timestamp + ":" + nonce)
    std::string dataToSign = authToken + ":" + std::to_string(timestamp) + ":" + nonce;
    std::string hmac = HMACAuthenticator::computeHmacSha256(deviceSecret, dataToSign);

    ESP_LOGD(TAG, "Auth - Token: %s", authToken.c_str());
    ESP_LOGD(TAG, "Auth - Timestamp: %lu", (unsigned long)timestamp);
    ESP_LOGD(TAG, "Auth - Nonce: %s", nonce.c_str());
    ESP_LOGD(TAG, "Auth - HMAC: %s", hmac.c_str());

    std::map<std::string, std::string> headers;
    headers[CalaosProtocol::AUTH_HEADER_TOKEN] = "Bearer " + authToken;
    headers[CalaosProtocol::AUTH_HEADER_TIMESTAMP] = std::to_string(timestamp);
    headers[CalaosProtocol::AUTH_HEADER_NONCE] = nonce;
    headers[CalaosProtocol::AUTH_HEADER_HMAC] = hmac;
    headers[CalaosProtocol::FW_HEADER_VERSION] = APP_VERSION;
    headers[CalaosProtocol::FW_HEADER_HARDWARE_ID] = HAL::getInstance().getSystem().getHardwareId();

    return headers;
}

void CalaosWebSocketManager::onMessage(const WebSocketMessage& message)
{
    // Nested in the socket's own scope on the target; the host tests enter
    // here directly.
    ExternalRamScope externalRam;

    // The payload stays at verbose level: a 12 KB config_update holds the
    // console for a second, while the other tasks keep allocating.
    ESP_LOGD(TAG, "Received message: %zu bytes", message.data.size());
    ESP_LOGV(TAG, "Message payload: %s", message.data.c_str());

    try
    {
        json j = json::parse(message.data);

        if (!j.contains("msg"))
        {
            ESP_LOGW(TAG, "Message missing 'msg' field");
            return;
        }

        std::string msgType = j["msg"];

        // Handlers read the DOM in place: a copy would double its footprint.
        const json* dataField = wire::find(j, "data");
        const json& data = dataField ? *dataField : emptyData;

        if (msgType == CalaosProtocol::MSG_IO_STATES)
            handleIoStates(data);
        else if (msgType == CalaosProtocol::MSG_IO_COLOR_TEMP)
            handleIoColorTemp(data);
        else if (msgType == CalaosProtocol::MSG_IO_STATE)
            handleIoState(data);
        else if (msgType == CalaosProtocol::MSG_CONFIG_UPDATE)
        {
            // Closed by the store once the pages are rebuilt.
            InternalHeapWatch::begin();
            handleConfigUpdate(data);
        }
        else if (msgType == CalaosProtocol::MSG_EVENT)
            handleEvent(data);
        else if (msgType == CalaosProtocol::MSG_FW_UPDATE_AVAILABLE)
            handleFirmwareUpdateAvailable(data);
        else if (msgType == CalaosProtocol::MSG_SET_BRIGHTNESS)
            handleSetBrightness(data);
        else if (msgType == CalaosProtocol::MSG_SET_PAGE)
            handleSetPage(data);
        else if (msgType == CalaosProtocol::MSG_NOTIFICATION)
            handleNotification(data);
        else if (msgType == CalaosProtocol::MSG_SET_RELAY)
            handleSetRelay(data);
        else if (msgType == CalaosProtocol::MSG_SET_STATE)
            handleSetStateReply(j);
        else
            ESP_LOGW(TAG, "Unknown message type: %s", msgType.c_str());
    }
    catch (const json::parse_error& e)
    {
        ESP_LOGE(TAG, "JSON parse error: %s", e.what());
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error handling message: %s", e.what());
    }
}

void CalaosWebSocketManager::onStateChanged(WebSocketState state)
{
    ESP_LOGI(TAG, "State changed: %d", static_cast<int>(state));
    currentState_ = state;

    if (state == WebSocketState::CONNECTED)
    {
        isConnecting_ = false;
        consecutiveHandshakeErrors_ = 0;  // Reset on successful connection
        AppDispatcher::getInstance().dispatch(AppEvent(AppEventType::WebSocketConnected));
    }
    else if (state == WebSocketState::CONNECTING)
    {
        isConnecting_ = true;
        AppDispatcher::getInstance().dispatch(AppEvent(AppEventType::WebSocketConnecting));
    }
    else if (state == WebSocketState::DISCONNECTED)
    {
        isConnecting_ = false;
        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::WebSocketDisconnected,
                    WebSocketDisconnectedData{"Disconnected", 0})
        );
    }
}

void CalaosWebSocketManager::onClose(int code, const std::string& reason)
{
    ESP_LOGI(TAG, "Connection closed: code=%d, reason=%s", code, reason.c_str());

    isConnecting_ = false;
    currentState_ = WebSocketState::DISCONNECTED;

    // Try to parse JSON error response from reason (server sends JSON body on auth errors)
    std::string errorString;
    std::string status;
    bool hasJsonError = parseAuthErrorResponse(reason, errorString, status);

    // Determine if this is an authentication failure based on:
    // 1. Parsed JSON error response
    // 2. Close code (4001 = unauthorized, 4003 = forbidden)
    // 3. Keywords in reason string
    WebSocketAuthErrorType errorType = WebSocketAuthErrorType::Unknown;
    int httpCode = 0;

    if (hasJsonError)
    {
        errorType = parseAuthErrorType(errorString);
        ESP_LOGI(TAG, "Parsed auth error: type=%d, error=%s, status=%s",
                static_cast<int>(errorType), errorString.c_str(), status.c_str());

        // Map error type to HTTP code for logging/debugging
        if (errorType == WebSocketAuthErrorType::InvalidToken ||
            errorType == WebSocketAuthErrorType::InvalidTimestamp ||
            errorType == WebSocketAuthErrorType::InvalidNonce)
        {
            httpCode = HTTP_UNAUTHORIZED;
        }
        else if (errorType == WebSocketAuthErrorType::InvalidHmac)
        {
            httpCode = HTTP_FORBIDDEN;
        }
        else if (errorType == WebSocketAuthErrorType::RateLimited)
        {
            httpCode = HTTP_TOO_MANY_REQUESTS;
        }
        else if (errorType == WebSocketAuthErrorType::MissingHeaders)
        {
            httpCode = HTTP_BAD_REQUEST;
        }
    }
    else if (code == WS_CLOSE_UNAUTHORIZED)
    {
        errorType = WebSocketAuthErrorType::InvalidToken;
        httpCode = HTTP_UNAUTHORIZED;
    }
    else if (code == WS_CLOSE_FORBIDDEN)
    {
        errorType = WebSocketAuthErrorType::InvalidHmac;
        httpCode = HTTP_FORBIDDEN;
    }
    else if (isAuthenticationError(code, reason))
    {
        // Fallback to keyword-based detection
        errorType = WebSocketAuthErrorType::Unknown;
    }

    // Handle auth failure
    if (errorType != WebSocketAuthErrorType::Unknown || isAuthenticationError(code, reason))
    {
        ESP_LOGE(TAG, "Authentication failed - errorType=%d, httpCode=%d",
                static_cast<int>(errorType), httpCode);

        // Disable auto-reconnect before dispatching to prevent reconnect attempts with bad credentials
        CalaosNet::instance().webSocketClient().setAutoReconnect(false);

        WebSocketAuthFailedData authData;
        authData.message = reason;
        authData.errorType = errorType;
        authData.httpCode = httpCode;
        authData.errorString = errorString;

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::WebSocketAuthFailed, authData)
        );
    }
    else
    {
        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::WebSocketDisconnected,
                    WebSocketDisconnectedData{reason, code})
        );
    }
}

void CalaosWebSocketManager::onError(NetworkResult error, const std::string& message)
{
    ESP_LOGE(TAG, "WebSocket error: %d - %s", static_cast<int>(error), message.c_str());

    // Try to parse JSON error response from message
    std::string errorString;
    std::string status;
    bool hasJsonError = parseAuthErrorResponse(message, errorString, status);

    if (hasJsonError)
    {
        WebSocketAuthErrorType errorType = parseAuthErrorType(errorString);
        ESP_LOGI(TAG, "Parsed auth error from error callback: type=%d, error=%s",
                static_cast<int>(errorType), errorString.c_str());

        // Determine HTTP code
        int httpCode = 0;
        if (errorType == WebSocketAuthErrorType::InvalidToken ||
            errorType == WebSocketAuthErrorType::InvalidTimestamp ||
            errorType == WebSocketAuthErrorType::InvalidNonce)
        {
            httpCode = HTTP_UNAUTHORIZED;
        }
        else if (errorType == WebSocketAuthErrorType::InvalidHmac)
        {
            httpCode = HTTP_FORBIDDEN;
        }
        else if (errorType == WebSocketAuthErrorType::RateLimited)
        {
            httpCode = HTTP_TOO_MANY_REQUESTS;
        }
        else if (errorType == WebSocketAuthErrorType::MissingHeaders)
        {
            httpCode = HTTP_BAD_REQUEST;
        }

        // Disable auto-reconnect for auth failures
        CalaosNet::instance().webSocketClient().setAutoReconnect(false);

        WebSocketAuthFailedData authData;
        authData.message = message;
        authData.errorType = errorType;
        authData.httpCode = httpCode;
        authData.errorString = errorString;

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::WebSocketAuthFailed, authData)
        );
        return;
    }

    // Track consecutive handshake errors - they often indicate auth failures
    // (e.g., server rejecting connection due to invalid HMAC)
    if (isHandshakeError(message))
    {
        consecutiveHandshakeErrors_++;
        ESP_LOGW(TAG, "Handshake error count: %d", consecutiveHandshakeErrors_);

        // After 3 consecutive handshake failures, assume auth failure
        if (consecutiveHandshakeErrors_ >= 3)
        {
            ESP_LOGE(TAG, "Too many handshake failures - assuming authentication failure");

            // Disable auto-reconnect before dispatching to prevent further attempts
            CalaosNet::instance().webSocketClient().setAutoReconnect(false);

            WebSocketAuthFailedData authData;
            authData.message = "Multiple handshake failures - credentials may be invalid";
            authData.errorType = WebSocketAuthErrorType::HandshakeFailure;
            authData.httpCode = 0;
            authData.errorString = "handshake_failure";

            AppDispatcher::getInstance().dispatch(
                AppEvent(AppEventType::WebSocketAuthFailed, authData)
            );
            return;
        }
    }

    AppDispatcher::getInstance().dispatch(
        AppEvent(AppEventType::WebSocketError,
                WebSocketErrorData{message})
    );
}

void CalaosWebSocketManager::handleIoColorTemp(const json& data)
{
    if (!data.is_object())
    {
        ESP_LOGW(TAG, "IO color temp data is not an object, ignoring");
        return;
    }

    // Adds to what io_states said: neither the state nor the flags are touched.
    IoStatesReceivedData batch;
    for (auto it = data.begin(); it != data.end(); ++it)
    {
        if (it.key().empty() || !it.value().is_object())
            continue;

        CalaosProtocol::IoState ioState;
        ioState.id = it.key();
        ioState.state_set = false;
        ioState.visible_set = false;
        ioState.enabled_set = false;
        wire::readColorTemp(it.value(), ioState);
        batch.ioStates[ioState.id] = ioState;
    }

    ESP_LOGI(TAG, "Parsed color temperature of %zu IOs", batch.ioStates.size());
    if (!batch.ioStates.empty())
        AppDispatcher::getInstance().dispatch(AppEvent(AppEventType::IoStatesReceived, batch));
}

void CalaosWebSocketManager::handleIoStates(const json& data)
{
    ESP_LOGI(TAG, "Handling IO states batch");
    ESP_LOGD(TAG, "IO states data type: %s", data.type_name());

    try
    {
        std::map<std::string, CalaosProtocol::IoState> ioStates;

        // Handle both array format [{io_id: "x", ...}, ...] and object format {id: {...}, ...}
        if (data.is_array())
        {
            for (const auto& ioData : data)
            {
                if (!ioData.is_object())
                {
                    ESP_LOGW(TAG, "IO state entry is not an object, skipping");
                    continue;
                }

                // Try both "io_id" and "id" keys for compatibility
                std::string ioId;
                if (!wire::idField(ioData, "io_id", ioId) && !wire::idField(ioData, "id", ioId))
                {
                    ESP_LOGW(TAG, "IO state missing 'io_id'/'id' field, skipping");
                    continue;
                }

                CalaosProtocol::IoState ioState;
                ioState.id = ioId;
                wire::readIoFields(ioData, ioState);

                ioStates[ioId] = ioState;
            }
        }
        else if (data.is_object())
        {
            for (auto it = data.begin(); it != data.end(); ++it)
            {
                const std::string& ioId = it.key();
                const json& ioData = it.value();

                CalaosProtocol::IoState ioState;
                ioState.id = ioId;

                if (ioId.empty())
                {
                    ESP_LOGW(TAG, "IO state with an empty key, skipping");
                    continue;
                }

                // The key is the id: it is what widgets look the IO up by
                if (ioData.is_object())
                {
                    wire::readIoFields(ioData, ioState);
                }
                else if (wire::scalarToString(ioData, ioState.state))
                {
                    // Bare value: nothing is known about visibility
                    ioState.visible_set = false;
                    ioState.enabled_set = false;
                }
                else
                {
                    ESP_LOGW(TAG, "IO state %s has an unsupported value, skipping", ioId.c_str());
                    continue;
                }

                ioStates[ioId] = ioState;
            }
        }
        else
        {
            ESP_LOGW(TAG, "IO states data is neither array nor object, ignoring");
            return;
        }

        ESP_LOGI(TAG, "Parsed %zu IO states", ioStates.size());

        // Dispatch event
        IoStatesReceivedData batch{ioStates};
        batch.authoritative = true;
        AppDispatcher::getInstance().dispatch(AppEvent(AppEventType::IoStatesReceived, batch));
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing IO states: %s", e.what());
    }
}

void CalaosWebSocketManager::handleIoState(const json& data)
{
    try
    {
        std::string ioId;
        if (!wire::idField(data, "io_id", ioId))
        {
            ESP_LOGW(TAG, "IO state update missing io_id");
            return;
        }

        // Create IoState with minimal info (will be merged with existing)
        CalaosProtocol::IoState ioState;
        ioState.id = ioId;
        ioState.state = wire::stringOr(data, "state");
        ioState.device = wire::deviceField(data);
        ioState.visible_set = false;
        ioState.enabled_set = false;

        ESP_LOGI(TAG, "IO state update: %s = %s", ioId.c_str(), ioState.state.c_str());

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::IoStateReceived,
                    IoStateReceivedData{ioState})
        );
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing IO state: %s", e.what());
    }
}

void CalaosWebSocketManager::handleSetStateReply(const json& message)
{
    auto ioId = refusedDeviceCommand(message);
    if (!ioId)
        return;

    ESP_LOGW(TAG, "Server refused the command for %s", ioId->c_str());
    AppDispatcher::getInstance().dispatch(
        AppEvent(AppEventType::IoCommandRefused, IoCommandRefusedData{*ioId})
    );
}

void CalaosWebSocketManager::handleConfigUpdate(const json& data)
{
    try
    {
        CalaosProtocol::RemoteUIConfig config;
        config.name = wire::stringOr(data, "name");

        // Handle room (can be string or object)
        if (const json* room = wire::find(data, "room"))
        {
            if (room->is_string())
                config.room = room->get<std::string>();
            else
                config.room = wire::stringOr(*room, "name");
        }

        config.theme = wire::stringOr(data, "theme", "dark");

        // Handle brightness typo in server (brigtness instead of brightness)
        config.brightness = wire::intField(data, "brigtness")
            .value_or(wire::intField(data, "brightness").value_or(80));

        config.timeout = wire::intField(data, "timeout").value_or(30);

        // Screensaver configuration (values can be int or string from server)
        config.screensaver_timeout = wire::intField(data, "screensaver_timeout").value_or(0);
        config.screensaver_dimming = wire::intField(data, "screensaver_dimming").value_or(0);

        config.screensaver_mode = wire::stringOr(data, "screensaver_mode", "black");
        config.screensaver_clock_timezone = wire::stringOr(data, "screensaver_clock_timezone");
        config.screensaver_clock_format = wire::stringOr(data, "screensaver_clock_format", "24");
        config.screensaver_clock_show_date = wire::stringOr(data, "screensaver_clock_show_date", "false");
        config.screensaver_clock_date_format = wire::stringOr(data, "screensaver_clock_date_format", "DD/MM/YYYY");
        config.screensaver_clock_seconds = wire::stringOr(data, "screensaver_clock_seconds", "false");

        // pages_json carries the grid from the root level. The pages are
        // serialized in place, without building a second DOM around them.
        const int gridWidth = wire::intField(data, "grid_width").value_or(3);
        const int gridHeight = wire::intField(data, "grid_height").value_or(3);
        const json* pages = wire::find(data, "pages");
        config.pages_json = "{\"grid_height\":" + std::to_string(gridHeight) +
                            ",\"grid_width\":" + std::to_string(gridWidth) +
                            ",\"pages\":" + (pages ? pages->dump() : std::string("[]")) + "}";

        ESP_LOGI(TAG, "Config update: name=%s, grid=%dx%d, pages=%zu",
                config.name.c_str(), gridWidth, gridHeight, pages ? pages->size() : 0);

        // Batch all IO states into a single event to avoid flooding the event queue
        const json* ioItems = wire::find(data, "io_items");
        if (ioItems && ioItems->is_array())
        {
            // The full io_states batch follows: a known IO keeps its state until
            // then, and one the server no longer sends must not linger.
            IoStatesReceivedData batchData;
            batchData.replace = true;
            for (const auto& ioItem : *ioItems)
            {
                CalaosProtocol::IoState ioState;
                if (!wire::idField(ioItem, "id", ioState.id))
                {
                    ESP_LOGW(TAG, "io_items entry without a string id, skipping");
                    continue;
                }

                ioState.type = wire::stringOr(ioItem, "type");
                ioState.gui_type = wire::stringOr(ioItem, "gui_type");
                ioState.name = wire::stringOr(ioItem, "name");
                ioState.visible = wire::flagOr(ioItem, "visible", true);
                ioState.enabled = wire::flagOr(ioItem, "rw", true);
                // Default for an IO not seen yet; a known one keeps its state
                ioState.state = "false";
                ioState.state_set = false;
                // The item list is the reference for the bounds: none means no CT,
                // which is also what an older server sends.
                wire::readColorTemp(ioItem, ioState);
                ioState.ct_bounds_set = true;

                batchData.ioStates[ioState.id] = ioState;
            }

            ESP_LOGI(TAG, "Dispatching %zu IO states as batch", batchData.ioStates.size());
            AppDispatcher::getInstance().dispatch(
                AppEvent(AppEventType::IoStatesReceived, batchData)
            );
        }

        // Dispatch config event
        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::ConfigUpdateReceived,
                    ConfigUpdateReceivedData{std::move(config)})
        );

        // Send initial relay states to server
        int relayCount = HAL::getInstance().getRelay().getRelayCount();
        for (int i = 1; i <= relayCount; i++)
        {
            bool relayState = HAL::getInstance().getRelay().getRelayState(i);
            sendRelayState(i, relayState);
        }
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing config update: %s", e.what());
    }
}

void CalaosWebSocketManager::handleEvent(const json& data)
{
    try
    {
        std::string typeStr = wire::stringOr(data, "type_str");

        if (typeStr == "io_changed")
        {
            if (!data.contains("data") || !data["data"].is_object())
            {
                ESP_LOGW(TAG, "Event io_changed missing data object");
                return;
            }

            const json& eventData = data["data"];
            std::string ioId;
            if (!wire::idField(eventData, "id", ioId))
            {
                ESP_LOGW(TAG, "Event io_changed missing id");
                return;
            }

            CalaosProtocol::IoState ioState;
            ioState.id = ioId;
            ioState.state = wire::stringOr(eventData, "state");
            ioState.device = wire::deviceField(eventData);
            wire::readColorTemp(eventData, ioState);
            ioState.visible_set = false;
            ioState.enabled_set = false;

            ESP_LOGI(TAG, "Event io_changed: %s = %s", ioId.c_str(), ioState.state.c_str());

            AppDispatcher::getInstance().dispatch(
                AppEvent(AppEventType::IoStateReceived,
                        IoStateReceivedData{ioState})
            );
        }
        else
        {
            ESP_LOGD(TAG, "Ignoring event type: %s", typeStr.c_str());
        }
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing event: %s", e.what());
    }
}

void CalaosWebSocketManager::handleFirmwareUpdateAvailable(const json& data)
{
    try
    {
        OtaUpdateAvailableData otaData;
        otaData.hardwareId = data.value("hardware_id", "");
        otaData.version = data.value("version", "");
        otaData.checksumSha256 = data.value("checksum_sha256", "");
        std::string downloadPath = data.value("download_url", "");
        otaData.releaseNotes = data.value("release_notes", "");
        otaData.name = data.value("name", "");

        if (otaData.version.empty() || downloadPath.empty())
        {
            ESP_LOGW(TAG, "Firmware update available but missing required fields");
            return;
        }

        // Verify hardware_id matches this device
        if (otaData.hardwareId != BOARD_HARDWARE_ID)
        {
            ESP_LOGW(TAG, "Firmware update hardware_id mismatch: received '%s', expected '%s'",
                     otaData.hardwareId.c_str(), BOARD_HARDWARE_ID);
            return;
        }

        // Skip OTA for development builds (version "git")
        if (std::string(APP_VERSION) == "git")
        {
            ESP_LOGI(TAG, "Development build detected (version 'git'), skipping OTA update");
            return;
        }

        // Skip update if proposed version is already installed
        if (otaData.version == APP_VERSION)
        {
            ESP_LOGI(TAG, "Firmware version %s is already installed, skipping update", otaData.version.c_str());
            return;
        }

        // Build absolute URL from relative path
        // Use DeviceConfig (priority) or provisioning manager for server info
        std::string serverHost;
        uint16_t serverPort = CalaosProtocol::WS_PORT;
        bool serverSsl = false;

        auto& devCfg = DeviceConfig::getInstance();
        if (devCfg.isLoaded() && devCfg.hasServerHost())
        {
            serverHost = devCfg.getServerHost();
            serverPort = devCfg.getServerPort();
            serverSsl = devCfg.getServerSsl();
        }
        else
        {
            ProvisioningManager& provMgr = getProvisioningManager();
            serverHost = provMgr.getServerUrl();
        }

        if (serverHost.empty())
        {
            ESP_LOGE(TAG, "Cannot build download URL: server URL not configured");
            return;
        }

        std::ostringstream urlBuilder;
        urlBuilder << (serverSsl ? "https://" : "http://") << serverHost << ":" << serverPort << downloadPath;
        otaData.downloadUrl = urlBuilder.str();

        ESP_LOGI(TAG, "Firmware update available: v%s for %s",
                 otaData.version.c_str(), otaData.hardwareId.c_str());
        ESP_LOGI(TAG, "Download URL: %s", otaData.downloadUrl.c_str());

        if (!otaData.releaseNotes.empty())
        {
            ESP_LOGI(TAG, "Release notes: %s", otaData.releaseNotes.c_str());
        }

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::OtaUpdateAvailable, otaData)
        );
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing firmware update available: %s", e.what());
    }
}

void CalaosWebSocketManager::handleSetBrightness(const json& data)
{
    try
    {
        int brightness = data.value("brightness", -1);
        if (brightness < 0 || brightness > 100)
        {
            ESP_LOGW(TAG, "Invalid brightness value: %d", brightness);
            return;
        }

        ESP_LOGI(TAG, "Set brightness: %d", brightness);

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::BrightnessChanged,
                    BrightnessChangedData{brightness})
        );
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing set_brightness: %s", e.what());
    }
}

void CalaosWebSocketManager::handleSetPage(const json& data)
{
    try
    {
        std::string pageId = data.value("page_id", "");
        if (pageId.empty())
        {
            ESP_LOGW(TAG, "Missing page_id in set_page");
            return;
        }

        ESP_LOGI(TAG, "Set page: %s", pageId.c_str());

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::PageChangeRequested,
                    PageChangeRequestedData{pageId})
        );
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing set_page: %s", e.what());
    }
}

void CalaosWebSocketManager::handleNotification(const json& data)
{
    try
    {
        std::string message = data.value("message", "");
        if (message.empty())
        {
            ESP_LOGW(TAG, "Empty notification message");
            return;
        }

        ESP_LOGI(TAG, "Notification: %s", message.c_str());

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::NotificationReceived,
                    NotificationReceivedData{message})
        );
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing notification: %s", e.what());
    }
}

void CalaosWebSocketManager::handleSetRelay(const json& data)
{
    try
    {
        int relay = data.value("relay", 0);
        int relayCount = HAL::getInstance().getRelay().getRelayCount();

        if (relay < 1 || relay > relayCount)
        {
            ESP_LOGW(TAG, "Invalid relay number: %d (board has %d relays)", relay, relayCount);
            return;
        }

        bool state = data.value("state", false);

        ESP_LOGI(TAG, "Set relay %d to %s", relay, state ? "ON" : "OFF");

        HalResult result = HAL::getInstance().getRelay().setRelay(relay, state);
        if (result != HalResult::OK)
        {
            ESP_LOGE(TAG, "Failed to set relay %d", relay);
            return;
        }

        // Read back actual state and confirm to server
        bool actualState = HAL::getInstance().getRelay().getRelayState(relay);
        sendRelayState(relay, actualState);

        AppDispatcher::getInstance().dispatch(
            AppEvent(AppEventType::RelayStateChanged,
                    RelayStateChangedData{relay, actualState})
        );
    }
    catch (const std::exception& e)
    {
        ESP_LOGE(TAG, "Error parsing set_relay: %s", e.what());
    }
}

bool CalaosWebSocketManager::isAuthenticationError(int closeCode, const std::string& reason)
{
    // Check for specific close codes indicating auth failure
    if (closeCode == WS_CLOSE_UNAUTHORIZED || closeCode == WS_CLOSE_FORBIDDEN)
        return true;

    // Check for authentication-related keywords in reason
    std::string lowerReason = reason;
    std::transform(lowerReason.begin(), lowerReason.end(), lowerReason.begin(), ::tolower);

    return lowerReason.find("auth") != std::string::npos ||
           lowerReason.find("unauthorized") != std::string::npos ||
           lowerReason.find("forbidden") != std::string::npos ||
           lowerReason.find("invalid") != std::string::npos ||
           lowerReason.find("hmac") != std::string::npos ||
           lowerReason.find("signature") != std::string::npos ||
           lowerReason.find("token") != std::string::npos;
}

bool CalaosWebSocketManager::isHandshakeError(const std::string& message)
{
    std::string lowerMessage = message;
    std::transform(lowerMessage.begin(), lowerMessage.end(), lowerMessage.begin(), ::tolower);
    return lowerMessage.find("handshake") != std::string::npos;
}
