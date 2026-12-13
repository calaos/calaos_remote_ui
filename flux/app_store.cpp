#include "app_store.h"
#include "app_dispatcher.h"
#include "hal.h"
#include "logging.h"
#include "ota_policy.h"
#include "external_ram.h"

#include <optional>

static const char* TAG = "AppStore";

AppStore::AppStore()
{
    // Subscribe to dispatcher to receive events
    AppDispatcher::getInstance().subscribe([this](const AppEvent& event)
    {
        handleEvent(event);
    });
}

AppStore& AppStore::getInstance()
{
    static AppStore instance;
    return instance;
}

const AppState& AppStore::getState() const
{
    flux::LockGuard lock(mutex_);
    return state_;
}

AppState AppStore::getStateCopy() const
{
    flux::LockGuard lock(mutex_);
    return state_;
}

SubscriptionId AppStore::subscribe(StateChangeCallback callback)
{
    flux::LockGuard lock(mutex_);
    SubscriptionId id = nextSubscriptionId_++;
    subscribers_[id] = callback;
    return id;
}

void AppStore::unsubscribe(SubscriptionId id)
{
    flux::LockGuard lock(mutex_);
    subscribers_.erase(id);
}

bool AppStore::mergeIoState(const std::string& id, const CalaosProtocol::IoState& update, bool authoritative)
{
    if (id.empty())
        return false;

    auto it = state_.ioStates.find(id);
    if (it == state_.ioStates.end())
    {
        CalaosProtocol::IoState fresh = update;
        fresh.id = id;
        state_.ioStates[id] = std::move(fresh);
        return true;
    }

    CalaosProtocol::IoState& existing = it->second;
    const CalaosProtocol::IoState before = existing;

    // The state is always taken, even empty. The descriptive fields are only
    // replaced when sent, so a bare io_changed does not blank them.
    if (update.state_set)
        existing.state = update.state;
    if (!update.name.empty())
        existing.name = update.name;
    if (!update.type.empty())
        existing.type = update.type;
    if (!update.gui_type.empty())
        existing.gui_type = update.gui_type;
    if (update.brightness >= 0)
        existing.brightness = update.brightness;
    if (update.device || authoritative)
        existing.device = update.device;
    if (update.visible_set)
        existing.visible = update.visible;
    if (update.enabled_set)
        existing.enabled = update.enabled;
    if (update.ct_bounds_set)
    {
        existing.ct_min = update.ct_min;
        existing.ct_max = update.ct_max;
        if (!existing.hasColorTemp())
        {
            existing.ct = 0;
            existing.color_mode.clear();
        }
    }
    if (update.ct > 0)
        existing.ct = update.ct;
    if (!update.color_mode.empty())
        existing.color_mode = update.color_mode;

    return existing != before;
}

void AppStore::handleEvent(const AppEvent& event)
{
    ESP_LOGD(TAG, "Handling event type: %d", static_cast<int>(event.getType()));

    // The config copies and the page rebuild its subscribers run are the second
    // DOM of a config_update: they belong in PSRAM like the first one.
    std::optional<ExternalRamScope> externalRam;
    if (event.getType() == AppEventType::ConfigUpdateReceived)
        externalRam.emplace();

    bool stateChanged = false;
    AppState previousState;

    {
        flux::LockGuard lock(mutex_);
        previousState = state_;

        switch (event.getType())
        {
            case AppEventType::NetworkStatusChanged:
            {
                if (auto* data = event.getData<NetworkStatusChangedData>())
                {
                    state_.network.isConnected = data->isConnected;
                    state_.network.connectionType = data->connectionType;
                    stateChanged = true;
                }
                break;
            }

            case AppEventType::NetworkIpAssigned:
            {
                if (auto* data = event.getData<NetworkIpAssignedData>())
                {
                    state_.network.isReady = true;
                    state_.network.isConnected = true;
                    state_.network.hasTimeout = false;
                    state_.network.connectionType = data->connectionType;
                    state_.network.ipAddress = data->ipAddress;
                    state_.network.gateway = data->gateway;
                    state_.network.netmask = data->netmask;
                    state_.network.ssid = data->ssid;
                    state_.network.rssi = data->rssi;
                    stateChanged = true;
                }
                break;
            }

            case AppEventType::NetworkDisconnected:
            {
                state_.network.isConnected = false;
                state_.network.isReady = false;
                state_.network.hasTimeout = false;
                state_.network.connectionType = NetworkConnectionType::None;
                state_.network.ipAddress.clear();
                state_.network.gateway.clear();
                state_.network.netmask.clear();
                state_.network.ssid.clear();
                state_.network.rssi = 0;
                stateChanged = true;
                break;
            }

            case AppEventType::NetworkTimeout:
            {
                ESP_LOGD(TAG, "Network timeout event received, isReady=%d, isConnected=%d",
                         state_.network.isReady, state_.network.isConnected);
                // Only set timeout if no network connection is established at all
                if (!state_.network.isConnected)
                {
                    state_.network.hasTimeout = true;
                    stateChanged = true;
                    ESP_LOGD(TAG, "Setting hasTimeout=true, stateChanged=true");
                }
                else
                {
                    ESP_LOGD(TAG, "Network timeout ignored - already connected via %s",
                             state_.network.connectionType == NetworkConnectionType::Ethernet ? "Ethernet" : "WiFi");
                }
                break;
            }

            case AppEventType::NetworkRetryStarted:
            {
                state_.network.hasTimeout = false;
                state_.network.retryCount++;
                stateChanged = true;
                ESP_LOGI(TAG, "Network retry started (attempt %d)", state_.network.retryCount);
                break;
            }

            // NTP time synchronization events
            case AppEventType::NtpSyncStarted:
            {
                state_.ntp.isSyncing = true;
                state_.ntp.hasFailed = false;
                stateChanged = true;
                ESP_LOGD(TAG, "NTP sync started");
                break;
            }

            case AppEventType::NtpTimeSynced:
            {
                state_.ntp.isSyncing = false;
                state_.ntp.isSynced = true;
                state_.ntp.hasFailed = false;
                stateChanged = true;
                ESP_LOGI(TAG, "NTP time synchronized");
                break;
            }

            case AppEventType::NtpSyncFailed:
            {
                state_.ntp.isSyncing = false;
                state_.ntp.hasFailed = true;
                // Note: isSynced stays false until successful sync
                stateChanged = true;
                ESP_LOGW(TAG, "NTP sync failed");
                break;
            }

            case AppEventType::CalaosDiscoveryStarted:
            {
                state_.calaosServer.isDiscovering = true;
                state_.calaosServer.hasTimeout = false;
                stateChanged = true;
                ESP_LOGD(TAG, "Calaos discovery started");
                break;
            }

            case AppEventType::CalaosServerFound:
            {
                if (auto* data = event.getData<CalaosServerFoundData>())
                {
                    state_.calaosServer.addServer(data->serverIp, data->serverPort, data->serverSsl);
                    stateChanged = true;
                    ESP_LOGD(TAG, "Calaos server found: %s:%u (ssl=%s)", data->serverIp.c_str(),
                             data->serverPort, data->serverSsl ? "true" : "false");
                }
                break;
            }

            case AppEventType::CalaosDiscoveryTimeout:
            {
                state_.calaosServer.isDiscovering = false;
                state_.calaosServer.hasTimeout = true;
                stateChanged = true;
                ESP_LOGD(TAG, "Calaos discovery timeout");
                break;
            }

            case AppEventType::CalaosDiscoveryStopped:
            {
                state_.calaosServer.isDiscovering = false;
                stateChanged = true;
                ESP_LOGD(TAG, "Calaos discovery stopped");
                break;
            }

            case AppEventType::ProvisioningCodeGenerated:
            {
                if (auto* data = event.getData<ProvisioningCodeGeneratedData>())
                {
                    state_.provisioning.status = ProvisioningStatus::ShowingCode;
                    state_.provisioning.provisioningCode = data->provisioningCode;
                    state_.provisioning.macAddress = data->macAddress;
                    state_.provisioning.hasFailed = false;
                    stateChanged = true;
                    ESP_LOGD(TAG, "Provisioning code generated: %s", data->provisioningCode.c_str());
                }
                break;
            }

            case AppEventType::ProvisioningCompleted:
            {
                if (auto* data = event.getData<ProvisioningCompletedData>())
                {
                    state_.provisioning.status = ProvisioningStatus::Provisioned;
                    state_.provisioning.deviceId = data->deviceId;
                    state_.provisioning.serverUrl = data->serverUrl;
                    state_.provisioning.hasFailed = false;
                    stateChanged = true;
                    ESP_LOGD(TAG, "Provisioning completed: %s", data->deviceId.c_str());
                }
                break;
            }

            case AppEventType::ProvisioningFailed:
            {
                state_.provisioning.hasFailed = true;
                stateChanged = true;
                ESP_LOGD(TAG, "Provisioning failed");
                break;
            }

            case AppEventType::ProvisioningVerifyStarted:
            {
                state_.provisioning.status = ProvisioningStatus::Verifying;
                state_.provisioning.hasFailed = false;
                stateChanged = true;
                ESP_LOGD(TAG, "Provisioning verification started");
                break;
            }

            case AppEventType::ProvisioningVerifyFailed:
            {
                if (auto* data = event.getData<ProvisioningVerifyFailedData>())
                {
                    // On verification failure, we go back to showing code
                    state_.provisioning.status = ProvisioningStatus::ShowingCode;
                    state_.provisioning.hasFailed = !data->isNetworkError;
                    stateChanged = true;
                    ESP_LOGD(TAG, "Provisioning verification failed: %s (network=%d)",
                             data->errorMessage.c_str(), data->isNetworkError);
                }
                break;
            }

            case AppEventType::WebSocketConnecting:
            {
                state_.websocket.isConnecting = true;
                state_.websocket.isConnected = false;
                state_.websocket.hasError = false;
                state_.websocket.authFailed = false;
                stateChanged = true;
                ESP_LOGD(TAG, "WebSocket connecting");
                break;
            }

            case AppEventType::WebSocketConnected:
            {
                state_.websocket.isConnecting = false;
                state_.websocket.isConnected = true;
                state_.websocket.hasError = false;
                state_.websocket.authFailed = false;
                state_.websocket.errorMessage.clear();
                state_.websocket.lastConnectedTimestamp = HAL::getInstance().getSystem().getTimeMs();
                stateChanged = true;
                ESP_LOGD(TAG, "WebSocket connected");
                break;
            }

            case AppEventType::WebSocketDisconnected:
            {
                state_.websocket.isConnecting = false;
                state_.websocket.isConnected = false;
                stateChanged = true;
                ESP_LOGD(TAG, "WebSocket disconnected");
                break;
            }

            case AppEventType::WebSocketAuthFailed:
            {
                if (auto* data = event.getData<WebSocketAuthFailedData>())
                {
                    state_.websocket.isConnecting = false;
                    state_.websocket.isConnected = false;
                    state_.websocket.authFailed = true;
                    state_.websocket.hasError = true;
                    state_.websocket.errorMessage = data->message;
                    state_.websocket.authErrorType = data->errorType;
                    state_.websocket.authHttpCode = data->httpCode;
                    state_.websocket.authErrorString = data->errorString;
                    stateChanged = true;
                    ESP_LOGD(TAG, "WebSocket auth failed: %s (type=%d, http=%d, error=%s)",
                             data->message.c_str(),
                             static_cast<int>(data->errorType),
                             data->httpCode,
                             data->errorString.c_str());
                }
                break;
            }

            case AppEventType::WebSocketError:
            {
                if (auto* data = event.getData<WebSocketErrorData>())
                {
                    state_.websocket.hasError = true;
                    state_.websocket.errorMessage = data->errorMessage;
                    stateChanged = true;
                    ESP_LOGD(TAG, "WebSocket error: %s", data->errorMessage.c_str());
                }
                break;
            }

            case AppEventType::IoStateReceived:
            {
                if (auto* data = event.getData<IoStateReceivedData>())
                {
                    if (mergeIoState(data->ioState.id, data->ioState))
                    {
                        stateChanged = true;
                        ESP_LOGD(TAG, "IO state received: %s = %s",
                                 data->ioState.id.c_str(), data->ioState.state.c_str());
                    }
                }
                break;
            }

            case AppEventType::IoStatesReceived:
            {
                if (auto* data = event.getData<IoStatesReceivedData>())
                {
                    if (data->replace)
                    {
                        for (auto it = state_.ioStates.begin(); it != state_.ioStates.end();)
                        {
                            if (data->ioStates.count(it->first))
                                ++it;
                            else
                                it = state_.ioStates.erase(it);
                        }
                    }

                    for (const auto& [id, ioState] : data->ioStates)
                        mergeIoState(id, ioState, data->authoritative);

                    // A batch is always announced: it is the initial sync, and
                    // subscribers rely on it even when nothing differs.
                    stateChanged = true;
                    ESP_LOGD(TAG, "IO states received: %zu states", data->ioStates.size());
                }
                break;
            }

            case AppEventType::IoCommandRefused:
            {
                if (auto* data = event.getData<IoCommandRefusedData>())
                {
                    state_.ioCommandRefusals[data->ioId]++;
                    stateChanged = true;
                }
                break;
            }

            case AppEventType::ConfigUpdateReceived:
            {
                if (auto* data = event.getData<ConfigUpdateReceivedData>())
                {
                    state_.config = data->config;
                    stateChanged = true;
                    ESP_LOGD(TAG, "Config update received: %s", data->config.name.c_str());
                }
                break;
            }

            // OTA update events
            case AppEventType::OtaUpdateAvailable:
            {
                if (auto* data = event.getData<OtaUpdateAvailableData>())
                {
                    // The server offers again on every reconnection, also to a
                    // panel that is still downloading the same image.
                    if (OtaPolicy::ownsScreen(state_.ota))
                    {
                        ESP_LOGI(TAG, "OTA offer v%s ignored, an update is in progress", data->version.c_str());
                        break;
                    }
                    state_.ota.status = OtaStatus::Available;
                    state_.ota.updateAvailable = true;
                    state_.ota.version = data->version;
                    state_.ota.releaseNotes = data->releaseNotes;
                    state_.ota.downloadUrl = data->downloadUrl;
                    state_.ota.checksumSha256 = data->checksumSha256;
                    state_.ota.progress = 0;
                    state_.ota.errorMessage.clear();
                    stateChanged = true;
                    ESP_LOGI(TAG, "OTA update available: v%s", data->version.c_str());
                }
                break;
            }

            case AppEventType::OtaDownloadStarted:
            {
                state_.ota.status = OtaStatus::Downloading;
                state_.ota.progress = 0;
                state_.ota.bytesDownloaded = 0;
                state_.ota.errorMessage.clear();
                stateChanged = true;
                ESP_LOGI(TAG, "OTA download started");
                break;
            }

            case AppEventType::OtaProgress:
            {
                if (auto* data = event.getData<OtaProgressData>())
                {
                    state_.ota.progress = data->percent;
                    state_.ota.bytesDownloaded = data->bytesDownloaded;
                    state_.ota.totalBytes = data->totalBytes;
                    stateChanged = true;
                    ESP_LOGD(TAG, "OTA progress: %d%%", data->percent);
                }
                break;
            }

            case AppEventType::OtaInstalling:
            {
                state_.ota.status = OtaStatus::Installing;
                state_.ota.progress = 100;
                stateChanged = true;
                ESP_LOGI(TAG, "OTA installing");
                break;
            }

            case AppEventType::OtaComplete:
            {
                state_.ota.status = OtaStatus::Rebooting;
                stateChanged = true;
                ESP_LOGI(TAG, "OTA complete, rebooting");
                break;
            }

            case AppEventType::OtaError:
            {
                if (auto* data = event.getData<OtaErrorData>())
                {
                    state_.ota.status = OtaStatus::Error;
                    state_.ota.errorMessage = data->errorMessage;
                    stateChanged = true;
                    ESP_LOGE(TAG, "OTA error: %s", data->errorMessage.c_str());
                }
                break;
            }

            case AppEventType::OtaReset:
            {
                // Sent by the error screen a few seconds after the error: a
                // retry may have started in between.
                if (OtaPolicy::ownsScreen(state_.ota))
                    break;
                // Reset OTA state to Idle after error, allowing normal operation
                state_.ota.status = OtaStatus::Idle;
                state_.ota.updateAvailable = false;
                state_.ota.progress = 0;
                state_.ota.errorMessage.clear();
                stateChanged = true;
                ESP_LOGI(TAG, "OTA state reset to idle");
                break;
            }

            case AppEventType::ScreenSaverActivated:
            {
                state_.screensaverActive = true;
                stateChanged = true;
                ESP_LOGI(TAG, "Screensaver activated");
                break;
            }

            case AppEventType::ScreenSaverDeactivated:
            {
                state_.screensaverActive = false;
                stateChanged = true;
                ESP_LOGI(TAG, "Screensaver deactivated");
                break;
            }

            case AppEventType::BrightnessChanged:
            {
                if (auto* data = event.getData<BrightnessChangedData>())
                {
                    state_.config.brightness = data->brightness;
                    stateChanged = true;
                    ESP_LOGI(TAG, "Brightness changed to %d", data->brightness);
                }
                break;
            }

            case AppEventType::PageChangeRequested:
            {
                if (auto* data = event.getData<PageChangeRequestedData>())
                {
                    state_.requestedPageId = data->pageId;
                    stateChanged = true;
                    ESP_LOGI(TAG, "Page change requested: %s", data->pageId.c_str());
                }
                break;
            }

            case AppEventType::NotificationReceived:
            {
                if (auto* data = event.getData<NotificationReceivedData>())
                {
                    state_.notificationMessage = data->message;
                    state_.notificationVersion++;
                    stateChanged = true;
                    ESP_LOGI(TAG, "Notification received: %s", data->message.c_str());
                }
                break;
            }

            case AppEventType::RelayStateChanged:
            {
                if (auto* data = event.getData<RelayStateChangedData>())
                {
                    state_.relayStates[data->relay] = data->state;
                    stateChanged = true;
                    ESP_LOGI(TAG, "Relay %d state changed to %s", data->relay, data->state ? "ON" : "OFF");
                }
                break;
            }
        }
    }

    if (stateChanged)
    {
        if (state_ != previousState)
            ESP_LOGD(TAG, "State changed, notifying subscribers");
        else
            ESP_LOGD(TAG, "State changed (ioStates/config only), notifying subscribers");

        notifyStateChange();
    }

    if (event.getType() == AppEventType::ConfigUpdateReceived)
        InternalHeapWatch::end("config_update");
}

void AppStore::notifyStateChange()
{
    // Hold the mutex for the ENTIRE callback iteration (copy + invocation):
    // another task's unsubscribe (e.g. ~CalaosWidget destructed by app_main
    // under the LVGL lock) will block until the iteration completes, so the
    // lambda's captured `this` stays alive while we invoke it.
    //
    // Previously we released the mutex between copy and invocation, which
    // opened a window where a destructor could free the subscriber before its
    // copied lambda fired — manifesting as use-after-free crashes in LVGL
    // (lv_event_mark_deleted walking a corrupted list, function pointers
    // jumping into RAM, etc.).
    //
    // mutex_ is recursive (flux::Mutex), so a callback that re-enters AppStore
    // via getState() / subscribe() / unsubscribe() does not self-deadlock. We
    // iterate over a copy so an unsubscribe from inside a callback (same task,
    // recursive) cannot invalidate the iterator.
    flux::LockGuard lock(mutex_);
    if (shuttingDown_)
        return;
    auto subscribersCopy = subscribers_;
    auto stateCopy = state_;
    for (auto& [id, callback] : subscribersCopy)
        callback(stateCopy);
}

void AppStore::clearSubscribers()
{
    flux::LockGuard lock(mutex_);
    subscribers_.clear();
}

void AppStore::shutdown()
{
    ESP_LOGI(TAG, "Shutting down AppStore");
    flux::LockGuard lock(mutex_);
    shuttingDown_ = true;
    subscribers_.clear();
}

bool AppStore::isShuttingDown() const
{
    flux::LockGuard lock(mutex_);
    return shuttingDown_;
}