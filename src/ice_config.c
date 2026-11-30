// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include <string.h>

#include "ice_transport.h"
static int copy_string(char* out, size_t cap, const cJSON* value, int required) {
  if (!value && !required) {
    out[0] = 0;
    return 0;
  }
  if (!cJSON_IsString(value) || (!value->valuestring[0] && required) ||
      strlen(value->valuestring) >= cap)
    return -1;
  strcpy(out, value->valuestring);
  return 0;
}
static int server_url(K2IceConfig* config, const char* url, const char* user,
                      const char* password) {
  int tls = !strncmp(url, "turns:", 6);
  int turn = tls || !strncmp(url, "turn:", 5);
  unsigned transport = tls ? 2 : 0;
  if (!turn && strncmp(url, "stun:", 5)) return -2;
  if (strlen(url) > 320) return -1;
  char copy[321];
  strcpy(copy, url + (tls ? 6 : 5));
  char* query = strchr(copy, '?');
  if (query) {
    *query++ = 0;
    if (!strcmp(query, "transport=tcp") && turn)
      transport = tls ? 2 : 1;
    else if (strcmp(query, "transport=udp") || tls)
      return -2;
  }
#ifndef K2_ICE_NICE
  if (transport) return -2;
#endif
  unsigned port = tls ? 5349 : 3478;
  char* colon = strchr(copy, ':');
  if (colon) {
    *colon++ = 0;
    if (!*colon) return -1;
    port = 0;
    for (char* p = colon; *p; p++) {
      if (*p < '0' || *p > '9' || port > 6553) return -1;
      port = port * 10 + (unsigned)(*p - '0');
    }
    if (!port || port > 65535) return -1;
  }
  if (!*copy || strlen(copy) >= 256 ||
      strspn(copy, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") !=
          strlen(copy))
    return -1;
  if (!turn) {
    if (!config->stun_host[0]) {
      strcpy(config->stun_host, copy);
      config->stun_port = port;
    }
  } else {
    if (!*user || !*password || config->turn_count == 4) return -1;
    K2TurnServer* server = &config->turn[config->turn_count++];
    strcpy(server->host, copy);
    strcpy(server->username, user);
    strcpy(server->password, password);
    server->port = port;
    server->transport = transport;
  }
  return 0;
}
int k2_ice_config(K2IceConfig* config, const cJSON* value) {
  memset(config, 0, sizeof(*config));
  if (!cJSON_IsObject(value)) return -1;
  const cJSON* field;
  cJSON_ArrayForEach(field, value) {
    if (strcmp(field->string, "iceServers") && strcmp(field->string, "iceTransportPolicy"))
      return -1;
    for (const cJSON* prev = value->child; prev != field; prev = prev->next)
      if (!strcmp(prev->string, field->string)) return -1;
  }
  const cJSON* policy = cJSON_GetObjectItemCaseSensitive(value, "iceTransportPolicy");
  if (policy) {
    if (!cJSON_IsString(policy) ||
        (strcmp(policy->valuestring, "all") && strcmp(policy->valuestring, "relay")))
      return -1;
    config->relay_only = !strcmp(policy->valuestring, "relay");
  }
  const cJSON* servers = cJSON_GetObjectItemCaseSensitive(value, "iceServers");
  if (!cJSON_IsArray(servers) || cJSON_GetArraySize(servers) > 8) return -1;
  unsigned accepted = 0;
  const cJSON* server;
  cJSON_ArrayForEach(server, servers) {
    if (!cJSON_IsObject(server)) return -1;
    const cJSON* field;
    cJSON_ArrayForEach(field, server) {
      if (strcmp(field->string, "urls") && strcmp(field->string, "username") &&
          strcmp(field->string, "credential") && strcmp(field->string, "credentialType"))
        return -1;
      for (const cJSON* prev = server->child; prev != field; prev = prev->next)
        if (!strcmp(prev->string, field->string)) return -1;
    }
    char user[513], password[513];
    if (copy_string(user, sizeof(user), cJSON_GetObjectItemCaseSensitive(server, "username"), 0) ||
        copy_string(password, sizeof(password),
                    cJSON_GetObjectItemCaseSensitive(server, "credential"), 0))
      return -1;
    const cJSON* credential_type = cJSON_GetObjectItemCaseSensitive(server, "credentialType");
    if (credential_type &&
        (!cJSON_IsString(credential_type) || strcmp(credential_type->valuestring, "password")))
      return -1;
    const cJSON* urls = cJSON_GetObjectItemCaseSensitive(server, "urls");
    int count = cJSON_IsString(urls) ? 1 : cJSON_IsArray(urls) ? cJSON_GetArraySize(urls) : 0;
    if (count < 1 || count > 8) return -1;
    for (int i = 0; i < count; i++) {
      const cJSON* url = cJSON_IsString(urls) ? urls : cJSON_GetArrayItem(urls, i);
      if (!cJSON_IsString(url)) return -1;
      int result = server_url(config, url->valuestring, user, password);
      if (result == -1) return -1;
      if (!result) accepted++;
    }
    explicit_bzero(password, sizeof(password));
  }
  return (cJSON_GetArraySize(servers) && !accepted) || (config->relay_only && !config->turn_count)
             ? -1
             : 0;
}
