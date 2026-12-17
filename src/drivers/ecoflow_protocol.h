// Shared with the EcoFlowTray companion app; keep both copies in sync.
#pragma once
// EcoFlow cloud protocol pieces that do not need the network: request bodies, signatures and
// decoding of what comes back. Two ways in:
//  * Account   - the e-mail and password of the EcoFlow app; the station's data arrives over MQTT,
//                the way the phone app gets it (unofficial, protocol as used by hassio-ecoflow-cloud).
//  * Developer - Access Key / Secret Key from developer.ecoflow.com; HTTPS polling of quota/all.
#include <cstdint>
#include <map>
#include <string>

#include "ecoflow_status.h"

namespace ecoflow {

enum class EcoAuthMode { Account = 0, Developer = 1 };

struct EcoConfig {
    EcoAuthMode mode = EcoAuthMode::Account;
    std::string email, password;        // Account
    std::string accessKey, secretKey;   // Developer
    std::string serial;                 // station serial number, e.g. BK11ZEB4xxxxxxxx
    std::string apiHost = "api.ecoflow.com"; // or api-e.ecoflow.com (Europe)
    bool Complete() const {
        if (serial.empty()) return false;
        return mode == EcoAuthMode::Account ? !email.empty() && !password.empty()
                                            : !accessKey.empty() && !secretKey.empty();
    }
};

std::string Base64(const std::string &in);

// ---- Account (app login + MQTT) ----
std::string LoginBody(const std::string &email, const std::string &password);
struct EcoLogin { std::string token, userId; };
bool ParseLogin(const std::string &body, EcoLogin &out, std::string &err);

struct EcoMqttCreds { std::string host, user, password; int port = 8883; };
bool ParseCertification(const std::string &body, EcoMqttCreds &out, std::string &err);

std::string MqttClientId(const std::string &userId, const std::string &randomHex32);
std::string TopicProperty(const std::string &sn);
std::string TopicGet(const std::string &userId, const std::string &sn);
std::string TopicGetReply(const std::string &userId, const std::string &sn);
std::string LatestQuotasPayload(uint32_t id);          // JSON models
std::string ProtobufGetAllPayload(uint32_t seq);      // protobuf models (DELTA 3, RIVER 3, DELTA Pro 3, ...)

// Decodes one MQTT message from the device (protobuf for STREAM / DELTA 3 / RIVER 3 / DELTA Pro 3 /
// PowerStream and other new models, JSON for older ones).
// Fills only what the message carries; returns true when it contained something useful.
// When trace is given, a readable dump of the message is appended to it (for --debug logs).
bool DecodeMqttPayload(const std::string &payload, EcoStatus &out, std::string *trace = nullptr);

// ---- Developer API ----
std::string OpenApiSignString(const std::map<std::string, std::string> &params, const std::string &accessKey,
                              const std::string &nonce, const std::string &timestampMs);
std::string OpenApiSign(const std::string &secretKey, const std::string &signString);
// Parses the body of GET /iot-open/sign/device/quota/all.
bool ParseOpenQuota(const std::string &body, EcoStatus &out, std::string &err);

// Reads the known battery keys of all models from a flat key/value map (shared by JSON paths).
// Returns true when anything useful was found (the level may still be missing in a partial update).
struct Json;
bool StatusFromQuotaJson(const Json &params, EcoStatus &out);

// Shared response check: {"code":"0","message":"Success",...}; err gets the server's message.
bool CheckEcoResponse(const Json &root, std::string &err);

} // namespace ecoflow
