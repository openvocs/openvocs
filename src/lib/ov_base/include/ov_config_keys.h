/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_config_keys.h
        @author         Markus Toepfer

        @date           2019-06-05

        @ingroup        ov_config_keys

        @brief          Definition of ov_config_keys.

                        This is a base set of keys using for JSON structures,
                        configurations or signaling events in ov_*


        ------------------------------------------------------------------------
*/
#ifndef ov_config_keys_h
#define ov_config_keys_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      API KEY DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_API_VOICE_CLIENT "voice client" /**< Configuration/JSON key 'voice client'. */
#define OV_KEY_API_ICE_PROXY_MANAGER "ice proxy manager" /**< Configuration/JSON key 'ice proxy manager'. */
#define OV_KEY_API_RESOURCE_MANAGER "resource manager" /**< Configuration/JSON key 'resource manager'. */
#define OV_KEY_API_ICE_PROXY_API "ice proxy" /**< Configuration/JSON key 'ice proxy'. */
#define OV_KEY_RECORDER "recorder" /**< Configuration/JSON key 'recorder'. */
#define OV_KEY_RECORDINGS "recordings" /**< Configuration/JSON key 'recordings'. */
#define OV_KEY_META "meta" /**< Configuration/JSON key 'meta'. */
#define OV_KEY_CLUSTER "cluster" /**< Configuration/JSON key 'cluster'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      MAIN KEY DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_CLIENT_API_TEST "client_api_test" /**< Configuration/JSON key 'client_api_test'. */

#define OV_KEY_PROCESSING "processing" /**< Configuration/JSON key 'processing'. */
#define OV_KEY_EMPTY "empty" /**< Configuration/JSON key 'empty'. */
#define OV_KEY_DEFAULTS "defaults" /**< Configuration/JSON key 'defaults'. */
#define OV_KEY_ANY "any" /**< Configuration/JSON key 'any'. */

#define OV_KEY_EVENTS "events" /**< Configuration/JSON key 'events'. */
#define OV_KEY_EVENT "event" /**< Configuration/JSON key 'event'. */
#define OV_KEY_UUID "uuid" /**< Configuration/JSON key 'uuid'. */
#define OV_KEY_TYPE "type" /**< Configuration/JSON key 'type'. */
#define OV_KEY_CLASS "class" /**< Configuration/JSON key 'class'. */
#define OV_KEY_PROTOCOL "protocol" /**< Configuration/JSON key 'protocol'. */
#define OV_KEY_ID "id" /**< Configuration/JSON key 'id'. */
#define OV_KEY_IO "io" /**< Configuration/JSON key 'io'. */
#define OV_KEY_VERSION "version" /**< Configuration/JSON key 'version'. */
#define OV_KEY_AVATAR "avatar" /**< Configuration/JSON key 'avatar'. */
#define OV_KEY_LOGO "logo" /**< Configuration/JSON key 'logo'. */
#define OV_KEY_NOTE "note" /**< Configuration/JSON key 'note'. */
#define OV_KEY_AGENT "agent" /**< Configuration/JSON key 'agent'. */
#define OV_KEY_MANAGER "manager" /**< Configuration/JSON key 'manager'. */

#define OV_KEY_LDAP "ldap" /**< Configuration/JSON key 'ldap'. */
#define OV_KEY_DB "db" /**< Configuration/JSON key 'db'. */
#define OV_KEY_CA "ca" /**< Configuration/JSON key 'ca'. */
#define OV_KEY_CA_FILE "CA file" /**< Configuration/JSON key 'CA file'. */
#define OV_KEY_CA_PATH "CA path" /**< Configuration/JSON key 'CA path'. */
#define OV_KEY_MULTICAST "multicast" /**< Configuration/JSON key 'multicast'. */

#define OV_KEY_INPUT "input" /**< Configuration/JSON key 'input'. */
#define OV_KEY_OUTPUT "output" /**< Configuration/JSON key 'output'. */

#define OV_KEY_APP "app" /**< Configuration/JSON key 'app'. */
#define OV_KEY_API "api" /**< Configuration/JSON key 'api'. */
#define OV_KEY_SIP "sip" /**< Configuration/JSON key 'sip'. */
#define OV_KEY_SIP_STATIC "sip static" /**< Configuration/JSON key 'sip static'. */

#define OV_KEY_LIMITS "limits" /**< Configuration/JSON key 'limits'. */
#define OV_KEY_LIMIT "limit" /**< Configuration/JSON key 'limit'. */
#define OV_KEY_UNLIMITED "unlimited" /**< Configuration/JSON key 'unlimited'. */
#define OV_KEY_CAPACITY "capacity" /**< Configuration/JSON key 'capacity'. */
#define OV_KEY_CALLBACK "callback" /**< Configuration/JSON key 'callback'. */
#define OV_KEY_USERDATA "userdata" /**< Configuration/JSON key 'userdata'. */
#define OV_KEY_RECONNECT "reconnect" /**< Configuration/JSON key 'reconnect'. */
#define OV_KEY_RECONNECT_USEC "reconnect (usec)" /**< Configuration/JSON key 'reconnect (usec)'. */

#define OV_KEY_CONNECT "connect" /**< Configuration/JSON key 'connect'. */
#define OV_KEY_CONNECTED "connected" /**< Configuration/JSON key 'connected'. */

#define OV_KEY_SECONDS "seconds" /**< Configuration/JSON key 'seconds'. */
#define OV_KEY_MILLISECONDS "milliseconds" /**< Configuration/JSON key 'milliseconds'. */
#define OV_KEY_MICROSECONDS "microseconds" /**< Configuration/JSON key 'microseconds'. */

#define OV_KEY_OWNER "owner" /**< Configuration/JSON key 'owner'. */
#define OV_KEY_ADMIN "admin" /**< Configuration/JSON key 'admin'. */

#define OV_KEY_FROM "from" /**< Configuration/JSON key 'from'. */
#define OV_KEY_TO "to" /**< Configuration/JSON key 'to'. */

#define OV_KEY_JOIN "join" /**< Configuration/JSON key 'join'. */
#define OV_KEY_LEAVE "leave" /**< Configuration/JSON key 'leave'. */

#define OV_KEY_RELEASE "release" /**< Configuration/JSON key 'release'. */
#define OV_KEY_ACQUIRE "acquire" /**< Configuration/JSON key 'acquire'. */

#define OV_KEY_LOGIN "login" /**< Configuration/JSON key 'login'. */
#define OV_KEY_AUTHENTICATE_PASSWORD "authenticate password" /**< Configuration/JSON key 'authenticate password'. */
#define OV_KEY_AUTHORISE "authorise" /**< Configuration/JSON key 'authorise'. */
#define OV_KEY_AUTHORIZE "authorize" /**< Configuration/JSON key 'authorize'. */

#define OV_KEY_LOGOUT "logout" /**< Configuration/JSON key 'logout'. */

#define OV_KEY_CONFIG "config" /**< Configuration/JSON key 'config'. */
#define OV_KEY_CONFIGURATION OV_KEY_CONFIG /**< Configuration constant OV_KEY_CONFIGURATION. */
#define OV_KEY_CONFIGURE "configure" /**< Configuration/JSON key 'configure'. */

#define OV_KEY_PORT "port" /**< Configuration/JSON key 'port'. */
#define OV_KEY_HOST "host" /**< Configuration/JSON key 'host'. */
#define OV_KEY_NETWORK "network" /**< Configuration/JSON key 'network'. */

#define OV_KEY_ASYNC "async" /**< Configuration/JSON key 'async'. */
#define OV_KEY_SYNC "sync" /**< Configuration/JSON key 'sync'. */

#define OV_KEY_BACKEND "backend" /**< Configuration/JSON key 'backend'. */
#define OV_KEY_FRONTEND "frontend" /**< Configuration/JSON key 'frontend'. */
#define OV_KEY_ENDPOINT "endpoint" /**< Configuration/JSON key 'endpoint'. */

#define OV_KEY_FORWARD "forward" /**< Configuration/JSON key 'forward'. */

#define OV_KEY_REMOTE "remote" /**< Configuration/JSON key 'remote'. */
#define OV_KEY_LOCAL "local" /**< Configuration/JSON key 'local'. */
#define OV_KEY_PROXY "proxy" /**< Configuration/JSON key 'proxy'. */
#define OV_KEY_ACCEPT "accept" /**< Configuration/JSON key 'accept'. */
#define OV_KEY_ACCEPT_TIMEOUT_USEC "accept timeout (usec)" /**< Configuration/JSON key 'accept timeout (usec)'. */
#define OV_KEY_TRIGGER_TIMEOUT_USEC "trigger timeout (usec)" /**< Configuration/JSON key 'trigger timeout (usec)'. */
#define OV_KEY_DEFAULT "default" /**< Configuration/JSON key 'default'. */

#define OV_KEY_MESSAGE "message" /**< Configuration/JSON key 'message'. */

#define OV_KEY_ICE "ice" /**< Configuration/JSON key 'ice'. */

#define OV_KEY_NAME "name" /**< Configuration/JSON key 'name'. */
#define OV_KEY_COLOR "color" /**< Configuration/JSON key 'color'. */
#define OV_KEY_RATE "rate" /**< Configuration/JSON key 'rate'. */
#define OV_KEY_CODE "code" /**< Configuration/JSON key 'code'. */
#define OV_KEY_HELP "help" /**< Configuration/JSON key 'help'. */
#define OV_KEY_STATE "state" /**< Configuration/JSON key 'state'. */
#define OV_KEY_STATUS "status" /**< Configuration/JSON key 'status'. */
#define OV_KEY_TRIGGER "trigger" /**< Configuration/JSON key 'trigger'. */
#define OV_KEY_CLOSE "close" /**< Configuration/JSON key 'close'. */

#define OV_KEY_AUTH "auth" /**< Configuration/JSON key 'auth'. */
#define OV_KEY_AUTHENTICATION "authentication" /**< Configuration/JSON key 'authentication'. */
#define OV_KEY_AUTHORIZATION "authorisation" /**< Configuration/JSON key 'authorisation'. */
#define OV_KEY_ACCOUNTING "accounting" /**< Configuration/JSON key 'accounting'. */

#define OV_KEY_DESC "description" /**< Configuration/JSON key 'description'. */
#define OV_KEY_DESCRIPTION OV_KEY_DESC /**< Configuration constant OV_KEY_DESCRIPTION. */
#define OV_KEY_EXT "extensions" /**< Configuration/JSON key 'extensions'. */
#define OV_KEY_EXTENTIONS OV_KEY_EXT /**< Configuration constant OV_KEY_EXTENTIONS. */
#define OV_KEY_PARAMS "parameter" /**< Configuration/JSON key 'parameter'. */
#define OV_KEY_PARAMETER OV_KEY_PARAMS /**< Configuration constant OV_KEY_PARAMETER. */
#define OV_KEY_COMP "component" /**< Configuration/JSON key 'component'. */
#define OV_KEY_COMPONENT OV_KEY_COMP /**< Configuration constant OV_KEY_COMPONENT. */
#define OV_KEY_PRIO "priority" /**< Configuration/JSON key 'priority'. */
#define OV_KEY_PRIORITY OV_KEY_PRIO /**< Configuration constant OV_KEY_PRIORITY. */
#define OV_KEY_ATTRIBUTES "attributes" /**< Configuration/JSON key 'attributes'. */

#define OV_KEY_SOFTWARE "software" /**< Configuration/JSON key 'software'. */
#define OV_KEY_TRANSPORT "transport" /**< Configuration/JSON key 'transport'. */
#define OV_KEY_REALM "realm" /**< Configuration/JSON key 'realm'. */
#define OV_KEY_RELAY "relay" /**< Configuration/JSON key 'relay'. */
#define OV_KEY_THREAD "thread" /**< Configuration/JSON key 'thread'. */
#define OV_KEY_THREADS "threads" /**< Configuration/JSON key 'threads'. */

#define OV_KEY_LIST "list" /**< Configuration/JSON key 'list'. */
#define OV_KEY_DICT "dict" /**< Configuration/JSON key 'dict'. */
#define OV_KEY_ITEM "item" /**< Configuration/JSON key 'item'. */
#define OV_KEY_PAIR "pair" /**< Configuration/JSON key 'pair'. */
#define OV_KEY_KEY "key" /**< Configuration/JSON key 'key'. */
#define OV_KEY_VALUE "value" /**< Configuration/JSON key 'value'. */

#define OV_KEY_CALL_ID "call-id" /**< Configuration/JSON key 'call-id'. */
#define OV_KEY_PAYLOAD "payload" /**< Configuration/JSON key 'payload'. */
#define OV_KEY_TAG "tag" /**< Configuration/JSON key 'tag'. */
#define OV_KEY_DIALOG "dialog" /**< Configuration/JSON key 'dialog'. */
#define OV_KEY_DIALOGS "dialogs" /**< Configuration/JSON key 'dialogs'. */

#define OV_KEY_SCHEME "scheme" /**< Configuration/JSON key 'scheme'. */
#define OV_KEY_QUERY "query" /**< Configuration/JSON key 'query'. */
#define OV_KEY_FRAGMENT "fragment" /**< Configuration/JSON key 'fragment'. */

#define OV_KEY_TIME "time" /**< Configuration/JSON key 'time'. */
#define OV_KEY_URI "uri" /**< Configuration/JSON key 'uri'. */
#define OV_KEY_GIT "git" /**< Configuration/JSON key 'git'. */

#define OV_KEY_NEXT "next" /**< Configuration/JSON key 'next'. */
#define OV_KEY_PREV "prev" /**< Configuration/JSON key 'prev'. */

#define OV_KEY_TIMER "timer" /**< Configuration/JSON key 'timer'. */
#define OV_KEY_TIMEOUT "timeout" /**< Configuration/JSON key 'timeout'. */
#define OV_KEY_TIMEOUT_SEC "timeout (sec)" /**< Configuration/JSON key 'timeout (sec)'. */
#define OV_KEY_TIMEOUT_USEC "timeout (usec)" /**< Configuration/JSON key 'timeout (usec)'. */
#define OV_KEY_RETRY "retry" /**< Configuration/JSON key 'retry'. */
#define OV_KEY_KEEPALIVE "keepalive" /**< Configuration/JSON key 'keepalive'. */
#define OV_KEY_KEEPALIVE_SEC "keepalive (sec)" /**< Configuration/JSON key 'keepalive (sec)'. */
#define OV_KEY_LIFETIME "lifetime" /**< Configuration/JSON key 'lifetime'. */
#define OV_KEY_GATHERING "gathering" /**< Configuration/JSON key 'gathering'. */
#define OV_KEY_GATHERING_USEC "gathering (usec)" /**< Configuration/JSON key 'gathering (usec)'. */

#define OV_KEY_MANAGEMENT "management" /**< Configuration/JSON key 'management'. */

#define OV_KEY_RETRANSMIT "retransmit (usec)" /**< Configuration/JSON key 'retransmit (usec)'. */
#define OV_KEY_MAX_LIFETIME "lifetime (usec)" /**< Configuration/JSON key 'lifetime (usec)'. */
#define OV_KEY_MAX_KEEPALIVE "keepalive (usec)" /**< Configuration/JSON key 'keepalive (usec)'. */
#define OV_KEY_MAX_INACTIVITY "inactivity (usec)" /**< Configuration/JSON key 'inactivity (usec)'. */
#define OV_KEY_MAX_PROGRESS_WAIT "progress wait (usec)" /**< Configuration/JSON key 'progress wait (usec)'. */
#define OV_KEY_MAX_LOGIN_TIMEOUT "login timeout (usec)" /**< Configuration/JSON key 'login timeout (usec)'. */
#define OV_KEY_MAX_BYTES_PER_CYCLE "max bytes per cycle" /**< Configuration/JSON key 'max bytes per cycle'. */
#define OV_KEY_MAX_BYTES_PER_WEBSOCKET_FRAME "max bytes per frame" /**< Configuration/JSON key 'max bytes per frame'. */
#define OV_KEY_AUTO_DISCOVERY "autodiscovery" /**< Configuration/JSON key 'autodiscovery'. */
#define OV_KEY_RECONNECT_TIMEOUT "reconnect timeout (usec)" /**< Configuration/JSON key 'reconnect timeout (usec)'. */
#define OV_KEY_RECONNECT_TIMEOUT_USEC OV_KEY_RECONNECT_TIMEOUT /**< Configuration constant OV_KEY_RECONNECT_TIMEOUT_USEC. */
#define OV_KEY_ANSWER_TIMEOUT "answer timeout (usec)" /**< Configuration/JSON key 'answer timeout (usec)'. */
#define OV_KEY_THREAD_LOCK_TIMEOUT "threadlock timeout (usec)" /**< Configuration/JSON key 'threadlock timeout (usec)'. */
#define OV_KEY_RESPONSE_TIMEOUT "response timeout (usec)" /**< Configuration/JSON key 'response timeout (usec)'. */
#define OV_KEY_STATE_SNAPSHOT_TIMEOUT "state snapshot (sec)" /**< Configuration/JSON key 'state snapshot (sec)'. */
#define OV_KEY_AUTH_SNAPSHOT_TIMEOUT "auth snapshot (sec)" /**< Configuration/JSON key 'auth snapshot (sec)'. */
#define OV_KEY_LDAP_TIMEOUT "ldap (sec)" /**< Configuration/JSON key 'ldap (sec)'. */

#define OV_KEY_CONNECTIVITY_CHECK "connectivity check" /**< Configuration/JSON key 'connectivity check'. */

#define OV_KEY_FOUNDATION "foundation" /**< Configuration/JSON key 'foundation'. */
#define OV_KEY_CONTROL "control" /**< Configuration/JSON key 'control'. */
#define OV_KEY_CONTROLING "controling" /**< Configuration/JSON key 'controling'. */

#define OV_KEY_IN "in" /**< Configuration/JSON key 'in'. */
#define OV_KEY_OUT "out" /**< Configuration/JSON key 'out'. */

#define OV_KEY_SEQUENCE_NUMBER "sequence_number" /**< Configuration/JSON key 'sequence_number'. */
#define OV_KEY_TIMESTAMP "timestamp" /**< Configuration/JSON key 'timestamp'. */

#define OV_KEY_INCOMING "incoming" /**< Configuration/JSON key 'incoming'. */
#define OV_KEY_OUTGOING "outgoing" /**< Configuration/JSON key 'outgoing'. */

#define OV_KEY_INTERCONNECT "interconnect" /**< Configuration/JSON key 'interconnect'. */
#define OV_KEY_INTERNAL "internal" /**< Configuration/JSON key 'internal'. */
#define OV_KEY_EXTERNAL "external" /**< Configuration/JSON key 'external'. */
#define OV_KEY_SECURE "secure" /**< Configuration/JSON key 'secure'. */
#define OV_KEY_BASE "base" /**< Configuration/JSON key 'base'. */

#define OV_KEY_REQUEST "request" /**< Configuration/JSON key 'request'. */
#define OV_KEY_RESPONSE "response" /**< Configuration/JSON key 'response'. */
#define OV_KEY_RESULT "result" /**< Configuration/JSON key 'result'. */

#define OV_KEY_CACHE "cache" /**< Configuration/JSON key 'cache'. */
#define OV_KEY_SETUP "setup" /**< Configuration/JSON key 'setup'. */

#define OV_KEY_CREATE "create" /**< Configuration/JSON key 'create'. */
#define OV_KEY_CREATED "created" /**< Configuration/JSON key 'created'. */
#define OV_KEY_UPDATE "update" /**< Configuration/JSON key 'update'. */
#define OV_KEY_UPDATED "updated" /**< Configuration/JSON key 'updated'. */
#define OV_KEY_DELETE "delete" /**< Configuration/JSON key 'delete'. */
#define OV_KEY_DELETED "deleted" /**< Configuration/JSON key 'deleted'. */

#define OV_KEY_USE "use" /**< Configuration/JSON key 'use'. */
#define OV_KEY_USED "used" /**< Configuration/JSON key 'used'. */

#define OV_KEY_SAVE "save" /**< Configuration/JSON key 'save'. */
#define OV_KEY_LOAD "load" /**< Configuration/JSON key 'load'. */
#define OV_KEY_PATH "path" /**< Configuration/JSON key 'path'. */

#define OV_KEY_PUBLIC "public" /**< Configuration/JSON key 'public'. */
#define OV_KEY_PRIVATE "private" /**< Configuration/JSON key 'private'. */
#define OV_KEY_SCOPE "scope" /**< Configuration/JSON key 'scope'. */

#define OV_KEY_DETAIL "detail" /**< Configuration/JSON key 'detail'. */

#define OV_KEY_OFFER "offer" /**< Configuration/JSON key 'offer'. */
#define OV_KEY_ANSWER "answer" /**< Configuration/JSON key 'answer'. */

#define OV_KEY_STATISTICS "statistics" /**< Configuration/JSON key 'statistics'. */
#define OV_KEY_LAST "last" /**< Configuration/JSON key 'last'. */
#define OV_KEY_BYTES "bytes" /**< Configuration/JSON key 'bytes'. */

#define OV_KEY_IO "io" /**< Configuration/JSON key 'io'. */
#define OV_KEY_TIMING "timing" /**< Configuration/JSON key 'timing'. */
#define OV_KEY_SIGNALING "signaling" /**< Configuration/JSON key 'signaling'. */

#define OV_KEY_LIST_CALLS "list_calls" /**< Configuration/JSON key 'list_calls'. */
#define OV_KEY_LIST_CALL_PERMISSIONS "list_call_permissions" /**< Configuration/JSON key 'list_call_permissions'. */
#define OV_KEY_LIST_PERMISSIONS "list_permissions" /**< Configuration/JSON key 'list_permissions'. */
#define OV_KEY_GET_STATUS "get_status" /**< Configuration/JSON key 'get_status'. */

#define OV_KEY_LIST_SIP_STATUS "list_sip_status" /**< Configuration/JSON key 'list_sip_status'. */

#define OV_KEY_KEYS "keys" /**< Configuration/JSON key 'keys'. */
#define OV_KEY_QUANTITY "quantiy" /**< Configuration/JSON key 'quantiy'. */

#define OV_KEY_MIXER_AQUIRED "mixer aquired" /**< Configuration/JSON key 'mixer aquired'. */
#define OV_KEY_MIXER_RELEASED "mixer released" /**< Configuration/JSON key 'mixer released'. */
#define OV_KEY_MIXER_LOST "mixer lost" /**< Configuration/JSON key 'mixer lost'. */

#define OV_KEY_CLIENT_LOGIN "client login" /**< Configuration/JSON key 'client login'. */
#define OV_KEY_CLIENT_LOGOUT "client logout" /**< Configuration/JSON key 'client logout'. */

#define OV_KEY_SESSION_CREATED "session created" /**< Configuration/JSON key 'session created'. */
#define OV_KEY_SESSION_CLOSED "session closed" /**< Configuration/JSON key 'session closed'. */

#define OV_KEY_WHITELIST "whitelist" /**< Configuration/JSON key 'whitelist'. */
#define OV_KEY_BLACKLIST "blacklist" /**< Configuration/JSON key 'blacklist'. */

#define OV_KEY_LAST_UPDATE "last update" /**< Configuration/JSON key 'last update'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      TYPE DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_SERVERS "servers" /**< Configuration/JSON key 'servers'. */
#define OV_KEY_SERVER "server" /**< Configuration/JSON key 'server'. */

#define OV_KEY_CLIENTS "clients" /**< Configuration/JSON key 'clients'. */
#define OV_KEY_CLIENT "client" /**< Configuration/JSON key 'client'. */

#define OV_KEY_CONNECTIONS "connections" /**< Configuration/JSON key 'connections'. */
#define OV_KEY_CONNECTION "connection" /**< Configuration/JSON key 'connection'. */
#define OV_KEY_LISTENER "listener" /**< Configuration/JSON key 'listener'. */

#define OV_KEY_TRANSACTIONS "transactions" /**< Configuration/JSON key 'transactions'. */
#define OV_KEY_TRANSACTION "transaction" /**< Configuration/JSON key 'transaction'. */

#define OV_KEY_SESSIONS "sessions" /**< Configuration/JSON key 'sessions'. */
#define OV_KEY_SESSION "session" /**< Configuration/JSON key 'session'. */

#define OV_KEY_STREAMS "streams" /**< Configuration/JSON key 'streams'. */
#define OV_KEY_STREAM "stream" /**< Configuration/JSON key 'stream'. */

#define OV_KEY_PAIRS "pairs" /**< Configuration/JSON key 'pairs'. */
#define OV_KEY_PAIR "pair" /**< Configuration/JSON key 'pair'. */

#define OV_KEY_SOCKETS "sockets" /**< Configuration/JSON key 'sockets'. */
#define OV_KEY_SOCKET "socket" /**< Configuration/JSON key 'socket'. */

#define OV_KEY_BASES "bases" /**< Configuration/JSON key 'bases'. */
#define OV_KEY_BASE "base" /**< Configuration/JSON key 'base'. */

#define OV_KEY_CANDIDATES "candidates" /**< Configuration/JSON key 'candidates'. */
#define OV_KEY_CANDIDATE "candidate" /**< Configuration/JSON key 'candidate'. */
#define OV_KEY_END_OF_CANDIDATES "end_of_candidates" /**< Configuration/JSON key 'end_of_candidates'. */

#define OV_KEY_ENTITY "entity" /**< Configuration/JSON key 'entity'. */
#define OV_KEY_MINIONS "minions" /**< Configuration/JSON key 'minions'. */

#define OV_KEY_MIXER "mixer" /**< Configuration/JSON key 'mixer'. */
#define OV_KEY_MULTIPLEXER "multiplexer" /**< Configuration/JSON key 'multiplexer'. */
#define OV_KEY_MULTIPLEXING "multiplexing" /**< Configuration/JSON key 'multiplexing'. */
#define OV_KEY_DYNAMIC "dynamic" /**< Configuration/JSON key 'dynamic'. */
#define OV_KEY_RECORDER "recorder" /**< Configuration/JSON key 'recorder'. */
#define OV_KEY_RECORDED "recorded" /**< Configuration/JSON key 'recorded'. */

#define OV_KEY_ROLL_AFTER_SECS "roll_after_secs" /**< Configuration/JSON key 'roll_after_secs'. */

#define OV_KEY_INTERFACES "interfaces" /**< Configuration/JSON key 'interfaces'. */
#define OV_KEY_INTERFACE "interface" /**< Configuration/JSON key 'interface'. */

#define OV_KEY_GROUP "group" /**< Configuration/JSON key 'group'. */
#define OV_KEY_GROUPS "groups" /**< Configuration/JSON key 'groups'. */

#define OV_KEY_AUTHENTICATION_REQUIRED "authentication required" /**< Configuration/JSON key 'authentication required'. */
#define OV_KEY_UNAUTHENTICATED "unauthenticated" /**< Configuration/JSON key 'unauthenticated'. */
#define OV_KEY_AUTHENTICATED "authenticated" /**< Configuration/JSON key 'authenticated'. */
#define OV_KEY_AUTHORIZED "authorized" /**< Configuration/JSON key 'authorized'. */

#define OV_KEY_REGISTRAR "registrar" /**< Configuration/JSON key 'registrar'. */
#define OV_KEY_REGISTER "register" /**< Configuration/JSON key 'register'. */
#define OV_KEY_UNREGISTER "unregister" /**< Configuration/JSON key 'unregister'. */

#define OV_KEY_PERMIT "permit" /**< Configuration/JSON key 'permit'. */
#define OV_KEY_REVOKE "revoke" /**< Configuration/JSON key 'revoke'. */

#define OV_KEY_PERMIT_CALL "permit_call" /**< Configuration/JSON key 'permit_call'. */
#define OV_KEY_REVOKE_CALL "revoke_call" /**< Configuration/JSON key 'revoke_call'. */

#define OV_KEY_CLOSE_ON_ERROR "close_on_error" /**< Configuration/JSON key 'close_on_error'. */
#define OV_KEY_CLOSE_ON_LOGOUT "close_on_logout" /**< Configuration/JSON key 'close_on_logout'. */

#define OV_KEY_FORCE_INTERFACES "force_interfaces" /**< Configuration/JSON key 'force_interfaces'. */
#define OV_KEY_DROP_CALLS_ON_RESMGR_LOSS "drop_calls_on_resmgr_loss" /**< Configuration/JSON key 'drop_calls_on_resmgr_loss'. */

#define OV_KEY_NAT_IP "nat_ip" /**< Configuration/JSON key 'nat_ip'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      SERVICES
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_RESOURCE_MANAGER "resource_manager" /**< Configuration/JSON key 'resource_manager'. */
#define OV_KEY_CHANNELS "channels" /**< Configuration/JSON key 'channels'. */
#define OV_KEY_INPUT "input" /**< Configuration/JSON key 'input'. */
#define OV_KEY_OUTPUT "output" /**< Configuration/JSON key 'output'. */
#define OV_KEY_ALSA "alsa" /**< Configuration/JSON key 'alsa'. */
#define OV_KEY_SIP_SERVER "sip_server" /**< Configuration/JSON key 'sip_server'. */
#define OV_KEY_SIP_SERVER "sip_server" /**< Configuration/JSON key 'sip_server'. */
#define OV_KEY_LOCAL_SIP_TCP_SOCKET "local_sip_tcp_socket" /**< Configuration/JSON key 'local_sip_tcp_socket'. */
#define OV_KEY_WEBGATEWAY "webgateway" /**< Configuration/JSON key 'webgateway'. */
#define OV_KEY_ANONYMITY "anonymity" /**< Configuration/JSON key 'anonymity'. */
#define OV_KEY_SHA256 "sha256" /**< Configuration/JSON key 'sha256'. */

#define OV_KEY_HASH "hash" /**< Configuration/JSON key 'hash'. */
#define OV_KEY_SALT "salt" /**< Configuration/JSON key 'salt'. */

#define OV_KEY_WORKFACTOR "workfactor" /**< Configuration/JSON key 'workfactor'. */
#define OV_KEY_BLOCKSIZE "blocksize" /**< Configuration/JSON key 'blocksize'. */
#define OV_KEY_PARALLEL "parallel" /**< Configuration/JSON key 'parallel'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      LOG AND INFO LEVEL KEYS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_EMERGENCY "emergency" /**< Configuration/JSON key 'emergency'. */
#define OV_KEY_ALERT "alert" /**< Configuration/JSON key 'alert'. */
#define OV_KEY_CRITICAL "critical" /**< Configuration/JSON key 'critical'. */
#define OV_KEY_WARNING "warning" /**< Configuration/JSON key 'warning'. */
#define OV_KEY_NOTICE "notice" /**< Configuration/JSON key 'notice'. */

#define OV_KEY_ERROR "error" /**< Configuration/JSON key 'error'. */
#define OV_KEY_ERRORS "errors" /**< Configuration/JSON key 'errors'. */
#define OV_KEY_SUCCESS "success" /**< Configuration/JSON key 'success'. */
#define OV_KEY_ANSWER "answer" /**< Configuration/JSON key 'answer'. */
#define OV_KEY_ANSWER_CLOSE "answer close" /**< Configuration/JSON key 'answer close'. */

#define OV_KEY_DEBUG "debug" /**< Configuration/JSON key 'debug'. */
#define OV_KEY_INFO "info" /**< Configuration/JSON key 'info'. */
#define OV_KEY_FAILURE "failure" /**< Configuration/JSON key 'failure'. */

#define OV_KEY_PROGRESS "progress" /**< Configuration/JSON key 'progress'. */
#define OV_KEY_MISMATCH "mismatch" /**< Configuration/JSON key 'mismatch'. */

#define OV_KEY_PRESENCE "presence" /**< Configuration/JSON key 'presence'. */
#define OV_KEY_FINGERPRINT "fingerprint" /**< Configuration/JSON key 'fingerprint'. */

#define OV_KEY_ACQUIRED "acquired" /**< Configuration/JSON key 'acquired'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      DISTRIBUTION TYPES
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_UNICAST "unicast" /**< Configuration/JSON key 'unicast'. */
#define OV_KEY_MULTICAST "multicast" /**< Configuration/JSON key 'multicast'. */
#define OV_KEY_BROADCAST "broadcast" /**< Configuration/JSON key 'broadcast'. */
#define OV_KEY_USER_BROADCAST "user_broadcast" /**< Configuration/JSON key 'user_broadcast'. */
#define OV_KEY_ROLE_BROADCAST "role_broadcast" /**< Configuration/JSON key 'role_broadcast'. */
#define OV_KEY_LOOP_BROADCAST "loop_broadcast" /**< Configuration/JSON key 'loop_broadcast'. */
#define OV_KEY_CHANNEL_BROADCAST "channel_broadcast" /**< Configuration/JSON key 'channel_broadcast'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      PROTOCOL TYPES
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_TCP "tcp" /**< Configuration/JSON key 'tcp'. */
#define OV_KEY_UDP "udp" /**< Configuration/JSON key 'udp'. */
#define OV_KEY_DTLS "dtls" /**< Configuration/JSON key 'dtls'. */
#define OV_KEY_STUN "stun" /**< Configuration/JSON key 'stun'. */
#define OV_KEY_TURN "turn" /**< Configuration/JSON key 'turn'. */
#define OV_KEY_SSL "ssl" /**< Configuration/JSON key 'ssl'. */
#define OV_KEY_TLS "tls" /**< Configuration/JSON key 'tls'. */
#define OV_KEY_LOCAL "local" /**< Configuration/JSON key 'local'. */

#define OV_KEY_SDP "sdp" /**< Configuration/JSON key 'sdp'. */
#define OV_KEY_JSON "json" /**< Configuration/JSON key 'json'. */
#define OV_KEY_UTF8 "utf8" /**< Configuration/JSON key 'utf8'. */

#define OV_KEY_WEBSOCKET "websocket" /**< Configuration/JSON key 'websocket'. */
#define OV_KEY_WEBSOCKETS "websockets" /**< Configuration/JSON key 'websockets'. */
#define OV_KEY_HTTP "http" /**< Configuration/JSON key 'http'. */
#define OV_KEY_HTTPS "https" /**< Configuration/JSON key 'https'. */

#define OV_KEY_RTP "rtp" /**< Configuration/JSON key 'rtp'. */
#define OV_KEY_RTCP "rtcp" /**< Configuration/JSON key 'rtcp'. */
#define OV_KEY_RTCP_MUX "rtcp-mux" /**< Configuration/JSON key 'rtcp-mux'. */
#define OV_KEY_SRTP "srtp" /**< Configuration/JSON key 'srtp'. */
#define OV_KEY_DTLS_SRTP "dtls srtp" /**< Configuration/JSON key 'dtls srtp'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      MEDIA TYPE DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_AUDIO "audio" /**< Configuration/JSON key 'audio'. */
#define OV_KEY_VIDEO "video" /**< Configuration/JSON key 'video'. */
#define OV_KEY_TEXT "text" /**< Configuration/JSON key 'text'. */
#define OV_KEY_DATA "data" /**< Configuration/JSON key 'data'. */

#define OV_KEY_MIME "mime" /**< Configuration/JSON key 'mime'. */
#define OV_KEY_EXTENSION "extension" /**< Configuration/JSON key 'extension'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      MEDIA KEY DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_PROTOCOL_SAVPF "UDP/TLS/RTP/SAVPF" /**< Configuration/JSON key 'UDP/TLS/RTP/SAVPF'. */
#define OV_KEY_PROTOCOL_SAVP "UDP/TLS/RTP/SAVP" /**< Configuration/JSON key 'UDP/TLS/RTP/SAVP'. */

#define OV_KEY_ADDRESS_TYPE "address type" /**< Configuration/JSON key 'address type'. */
#define OV_KEY_ADDRESS "address" /**< Configuration/JSON key 'address'. */
#define OV_KEY_ORIGIN "origin" /**< Configuration/JSON key 'origin'. */
#define OV_KEY_REPEAT "repeat" /**< Configuration/JSON key 'repeat'. */
#define OV_KEY_ZONE "zone" /**< Configuration/JSON key 'zone'. */
#define OV_KEY_BANDWIDTH "bandwidth" /**< Configuration/JSON key 'bandwidth'. */
#define OV_KEY_PORT_RTCP "port rtcp" /**< Configuration/JSON key 'port rtcp'. */
#define OV_KEY_FORMAT "format" /**< Configuration/JSON key 'format'. */

#define OV_KEY_EMAIL "email" /**< Configuration/JSON key 'email'. */
#define OV_KEY_PHONE "phone" /**< Configuration/JSON key 'phone'. */

#define OV_KEY_MEDIA "media" /**< Configuration/JSON key 'media'. */
#define OV_KEY_MEDIA_READY "media_ready" /**< Configuration/JSON key 'media_ready'. */
#define OV_KEY_CODEC "codec" /**< Configuration/JSON key 'codec'. */
#define OV_KEY_CODECS "codecs" /**< Configuration/JSON key 'codecs'. */
#define OV_KEY_CODEC "codec" /**< Configuration/JSON key 'codec'. */

#define OV_KEY_OPUS "opus" /**< Configuration/JSON key 'opus'. */
#define OV_KEY_G711 "g711" /**< Configuration/JSON key 'g711'. */
#define OV_KEY_PCM "pcm" /**< Configuration/JSON key 'pcm'. */

#define OV_KEY_STREAM_PARAMETERS "stream_parameters" /**< Configuration/JSON key 'stream_parameters'. */

#define OV_KEY_SAMPLE_RATE_HERTZ "sample_rate_hz" /**< Configuration/JSON key 'sample_rate_hz'. */

#define OV_KEY_FRAME_BUFFER "frame_buffer" /**< Configuration/JSON key 'frame_buffer'. */
#define OV_KEY_FRAME_LENGTH_USECS "frame_length_usecs" /**< Configuration/JSON key 'frame_length_usecs'. */
#define OV_KEY_LENGTH "length" /**< Configuration/JSON key 'length'. */

#define OV_KEY_ENDIANNESS "endianness" /**< Configuration/JSON key 'endianness'. */
#define OV_KEY_LITTLE_ENDIAN "little_endian" /**< Configuration/JSON key 'little_endian'. */
#define OV_KEY_BIG_ENDIAN "big_endian" /**< Configuration/JSON key 'big_endian'. */

#define OV_KEY_MODE "mode" /**< Configuration/JSON key 'mode'. */
#define OV_KEY_LAW "law" /**< Configuration/JSON key 'law'. */
#define OV_KEY_SET_SYNC_HEADER "set_sync_header" /**< Configuration/JSON key 'set_sync_header'. */

#define OV_KEY_REPOSITORY_ROOT_PATH "repository_root_path" /**< Configuration/JSON key 'repository_root_path'. */

// MEDIA STREAM PARAMETER KEYS
#define OV_KEY_SEND "send" /**< Configuration/JSON key 'send'. */
#define OV_KEY_RECV "recv" /**< Configuration/JSON key 'recv'. */
#define OV_KEY_NONE "none" /**< Configuration/JSON key 'none'. */

#define OV_KEY_INACTIVE "inactive" /**< Configuration/JSON key 'inactive'. */
#define OV_KEY_SEND_ONLY "sendonly" /**< Configuration/JSON key 'sendonly'. */
#define OV_KEY_RECV_ONLY "recvonly" /**< Configuration/JSON key 'recvonly'. */
#define OV_KEY_SEND_RECV "sendrecv" /**< Configuration/JSON key 'sendrecv'. */
#define OV_KEY_MAXPTIME "maxptime" /**< Configuration/JSON key 'maxptime'. */
#define OV_KEY_PTIME "ptime" /**< Configuration/JSON key 'ptime'. */
#define OV_KEY_MINPTIME "minptime" /**< Configuration/JSON key 'minptime'. */

#define OV_KEY_MSID "msid" /**< Configuration/JSON key 'msid'. */
#define OV_KEY_SSRC "ssrc" /**< Configuration/JSON key 'ssrc'. */
#define OV_KEY_CSRC "csrc" /**< Configuration/JSON key 'csrc'. */

#define OV_KEY_OVERWRITE_MSID "overwrite_msid" /**< Configuration/JSON key 'overwrite_msid'. */

#define OV_KEY_NOTIFY "notify" /**< Configuration/JSON key 'notify'. */

#define OV_KEY_MSTRACK "mstrack" /**< Configuration/JSON key 'mstrack'. */
#define OV_KEY_MID "mid" /**< Configuration/JSON key 'mid'. */

#define OV_KEY_RTPMAP "rtpmap" /**< Configuration/JSON key 'rtpmap'. */
#define OV_KEY_FMTP "fmtp" /**< Configuration/JSON key 'fmtp'. */

#define OV_KEY_VOLUME "volume" /**< Configuration/JSON key 'volume'. */
#define OV_KEY_VOLUME_DB "volume_db" /**< Configuration/JSON key 'volume_db'. */

#define OV_KEY_PAYLOAD_TYPE "payload_type" /**< Configuration/JSON key 'payload_type'. */

#define OV_KEY_TIMESTAMP_EPOCH "timestamp_epoch" /**< Configuration/JSON key 'timestamp_epoch'. */

#define OV_KEY_MSID_TO_FILTER OV_KEY_MSID "_to_filter" /**< Configuration constant OV_KEY_MSID_TO_FILTER. */

#define OV_KEY_VAD "vad" /**< Configuration/JSON key 'vad'. */
#define OV_KEY_ZERO_CROSSINGS_RATE_HERTZ "zero_crossings_rate_hertz" /**< Configuration/JSON key 'zero_crossings_rate_hertz'. */
#define OV_KEY_POWERLEVEL_DENSITY_DB "powerlevel_density_dbfs" /**< Configuration/JSON key 'powerlevel_density_dbfs'. */

#define OV_KEY_AGC "agc" /**< Configuration/JSON key 'agc'. */
#define OV_KEY_TARGET_LEVEL_DBFS "target_level_dbfs" /**< Configuration/JSON key 'target_level_dbfs'. */
#define OV_KEY_MIN_GAIN_DB "min_gain_db" /**< Configuration/JSON key 'min_gain_db'. */
#define OV_KEY_MAX_GAIN_DB "max_gain_db" /**< Configuration/JSON key 'max_gain_db'. */
#define OV_KEY_NOISE_GATE_DBFS "noise_gate_dbfs" /**< Configuration/JSON key 'noise_gate_dbfs'. */
#define OV_KEY_ATTACK_MS "attack_ms" /**< Configuration/JSON key 'attack_ms'. */
#define OV_KEY_RELEASE_MS "release_ms" /**< Configuration/JSON key 'release_ms'. */

#define OV_KEY_MAX_NUM_FRAMES "max_num_frames" /**< Configuration/JSON key 'max_num_frames'. */

#define OV_KEY_NORMALIZE_INPUT "normalize_input" /**< Configuration/JSON key 'normalize_input'. */

#define OV_KEY_CONFIG "config" /**< Configuration/JSON key 'config'. */

#define OV_KEY_LIEGE "signalling_server" /**< Configuration/JSON key 'signalling_server'. */

#define OV_KEY_MONITORING_FILE "monitoring_file" /**< Configuration/JSON key 'monitoring_file'. */

#define OV_KEY_RECONNECT_INTERVAL_SECS "reconnect_interval_secs" /**< Configuration/JSON key 'reconnect_interval_secs'. */

#define OV_KEY_OFFSET_LIMIT_USECS "offset_limit_usecs" /**< Configuration/JSON key 'offset_limit_usecs'. */
#define OV_KEY_LOCK_TIMEOUT_USECS "lock_timeout_usecs" /**< Configuration/JSON key 'lock_timeout_usecs'. */
#define OV_KEY_EXPIRE_INTERVAL_USECS "expire_interval (usecs)" /**< Configuration/JSON key 'expire_interval (usecs)'. */
#define OV_KEY_EXPIRE_NONCE_USECS "expire_nonce (usecs)" /**< Configuration/JSON key 'expire_nonce (usecs)'. */
#define OV_KEY_EXPIRE_PERMISSION_USECS "expire_permission (usecs)" /**< Configuration/JSON key 'expire_permission (usecs)'. */

#define OV_KEY_LOCK_TIMEOUT_MSECS "lock_timeout_msecs" /**< Configuration/JSON key 'lock_timeout_msecs'. */

#define OV_KEY_MESSAGE_QUEUE_CAPACITY "message_queue_capacity" /**< Configuration/JSON key 'message_queue_capacity'. */

#define OV_KEY_NUM_THREADS "num_threads" /**< Configuration/JSON key 'num_threads'. */
#define OV_KEY_NUM_PORTS "num_ports" /**< Configuration/JSON key 'num_ports'. */

#define OV_KEY_CACHE_ENABLED "enabled" /**< Configuration/JSON key 'enabled'. */
#define OV_KEY_CACHE_SIZES "sizes" /**< Configuration/JSON key 'sizes'. */

#define OV_KEY_MIX_MESSAGES "mix_messages" /**< Configuration/JSON key 'mix_messages'. */
#define OV_KEY_RTP_MESSAGES "rtp_messages" /**< Configuration/JSON key 'rtp_messages'. */
#define OV_KEY_RTP_FRAMES "rtp_frames" /**< Configuration/JSON key 'rtp_frames'. */
#define OV_KEY_RTP_KEEPALIVE "rtp_keepalive" /**< Configuration/JSON key 'rtp_keepalive'. */
#define OV_KEY_LISTS "lists" /**< Configuration/JSON key 'lists'. */
#define OV_KEY_VALUES "values" /**< Configuration/JSON key 'values'. */
#define OV_KEY_BUFFERS "buffers" /**< Configuration/JSON key 'buffers'. */
#define OV_KEY_BUFFER "buffer" /**< Configuration/JSON key 'buffer'. */

#define OV_KEY_COPY "copy" /**< Configuration/JSON key 'copy'. */

#define OV_KEY_TIEBREAKER "tiebreaker" /**< Configuration/JSON key 'tiebreaker'. */

#define OV_KEY_DESTINATION "destination" /**< Configuration/JSON key 'destination'. */
#define OV_KEY_DESTINATIONS "destinations" /**< Configuration/JSON key 'destinations'. */
#define OV_KEY_SOURCE "source" /**< Configuration/JSON key 'source'. */
#define OV_KEY_SOURCES "sources" /**< Configuration/JSON key 'sources'. */

#define OV_KEY_NUMBER "number" /**< Configuration/JSON key 'number'. */

#define OV_KEY_FRAMES "frames" /**< Configuration/JSON key 'frames'. */
#define OV_KEY_FRAME "frame" /**< Configuration/JSON key 'frame'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      STATE DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_PING "ping" /**< Configuration/JSON key 'ping'. */

#define OV_KEY_ON "on" /**< Configuration/JSON key 'on'. */
#define OV_KEY_OFF "off" /**< Configuration/JSON key 'off'. */

#define OV_KEY_DONE "done" /**< Configuration/JSON key 'done'. */
#define OV_KEY_INIT "init" /**< Configuration/JSON key 'init'. */
#define OV_KEY_RUNNING "running" /**< Configuration/JSON key 'running'. */

#define OV_KEY_GATHERED "gathered" /**< Configuration/JSON key 'gathered'. */
#define OV_KEY_GATHERING "gathering" /**< Configuration/JSON key 'gathering'. */

#define OV_KEY_START "start" /**< Configuration/JSON key 'start'. */
#define OV_KEY_STARTING "starting" /**< Configuration/JSON key 'starting'. */
#define OV_KEY_STARTED "started" /**< Configuration/JSON key 'started'. */

#define OV_KEY_STOP "stop" /**< Configuration/JSON key 'stop'. */
#define OV_KEY_STOPPING "stopping" /**< Configuration/JSON key 'stopping'. */
#define OV_KEY_STOPPED "stopped" /**< Configuration/JSON key 'stopped'. */

#define OV_KEY_CONTROLLING "controlling" /**< Configuration/JSON key 'controlling'. */
#define OV_KEY_CONTROLLED "controlled" /**< Configuration/JSON key 'controlled'. */

#define OV_KEY_ACTIVE "active" /**< Configuration/JSON key 'active'. */
#define OV_KEY_PASSIVE "passive" /**< Configuration/JSON key 'passive'. */
#define OV_KEY_UNSET "unset" /**< Configuration/JSON key 'unset'. */

#define OV_KEY_ACTIVATE "activate" /**< Configuration/JSON key 'activate'. */
#define OV_KEY_DEACTIVATE "deactivate" /**< Configuration/JSON key 'deactivate'. */

#define OV_KEY_CONCLUDE "conclude" /**< Configuration/JSON key 'conclude'. */
#define OV_KEY_CONCLUDING "concluding" /**< Configuration/JSON key 'concluding'. */
#define OV_KEY_CONCLUDED "concluded" /**< Configuration/JSON key 'concluded'. */

#define OV_KEY_COMPLETE "complete" /**< Configuration/JSON key 'complete'. */
#define OV_KEY_COMPLETING "completing" /**< Configuration/JSON key 'completing'. */
#define OV_KEY_COMPLETED "completed" /**< Configuration/JSON key 'completed'. */

#define OV_KEY_VALID "valid" /**< Configuration/JSON key 'valid'. */
#define OV_KEY_INVALID "invalid" /**< Configuration/JSON key 'invalid'. */

#define OV_KEY_VALID_FROM "valid_from" /**< Configuration/JSON key 'valid_from'. */
#define OV_KEY_VALID_UNTIL "valid_until" /**< Configuration/JSON key 'valid_until'. */

#define OV_KEY_BUFFERING "buffering" /**< Configuration/JSON key 'buffering'. */
#define OV_KEY_STRICT "strict" /**< Configuration/JSON key 'strict'. */
#define OV_KEY_RESTRICT "restrict" /**< Configuration/JSON key 'restrict'. */

#define OV_KEY_DROP "drop" /**< Configuration/JSON key 'drop'. */

#define OV_KEY_ENABLED "enabled" /**< Configuration/JSON key 'enabled'. */
#define OV_KEY_DISABLED "disabled" /**< Configuration/JSON key 'disabled'. */

#define OV_KEY_ENABLE "enable" /**< Configuration/JSON key 'enable'. */
#define OV_KEY_DISABLE "disable" /**< Configuration/JSON key 'disable'. */

#define OV_KEY_READY "ready" /**< Configuration/JSON key 'ready'. */
#define OV_KEY_SELECTED "selected" /**< Configuration/JSON key 'selected'. */
#define OV_KEY_PROFILE "profile" /**< Configuration/JSON key 'profile'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      VOCS KEY DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_TALK "talk" /**< Configuration/JSON key 'talk'. */
#define OV_KEY_MONITOR "monitor" /**< Configuration/JSON key 'monitor'. */
#define OV_KEY_LISTEN "listen" /**< Configuration/JSON key 'listen'. */
#define OV_KEY_ABBREVIATION "abbreviation" /**< Configuration/JSON key 'abbreviation'. */
#define OV_KEY_DOMAIN "domain" /**< Configuration/JSON key 'domain'. */
#define OV_KEY_DOMAINS "domains" /**< Configuration/JSON key 'domains'. */
#define OV_KEY_LAYOUT "layout" /**< Configuration/JSON key 'layout'. */
#define OV_KEY_LAYOUT_POSITION "layout_position" /**< Configuration/JSON key 'layout_position'. */
#define OV_KEY_SETTINGS "settings" /**< Configuration/JSON key 'settings'. */
#define OV_KEY_PARTICIPANTS "participants" /**< Configuration/JSON key 'participants'. */

#define OV_KEY_PERMISSION "permission" /**< Configuration/JSON key 'permission'. */
#define OV_KEY_PERMISSIONS "permissions" /**< Configuration/JSON key 'permissions'. */
#define OV_KEY_PERCENT "percent" /**< Configuration/JSON key 'percent'. */

#define OV_KEY_PTT "ptt" /**< Configuration/JSON key 'ptt'. */

#define OV_KEY_PASSWORD "password" /**< Configuration/JSON key 'password'. */
#define OV_KEY_PASS OV_KEY_PASSWORD /**< Configuration constant OV_KEY_PASS. */

#define OV_KEY_USER "user" /**< Configuration/JSON key 'user'. */
#define OV_KEY_USERS "users" /**< Configuration/JSON key 'users'. */

#define OV_KEY_ROLE "role" /**< Configuration/JSON key 'role'. */
#define OV_KEY_ROLES "roles" /**< Configuration/JSON key 'roles'. */

#define OV_KEY_LOOP "loop" /**< Configuration/JSON key 'loop'. */
#define OV_KEY_LOOPS "loops" /**< Configuration/JSON key 'loops'. */
#define OV_KEY_MERGE "merge" /**< Configuration/JSON key 'merge'. */
#define OV_KEY_MERGES "merges" /**< Configuration/JSON key 'merges'. */

#define OV_KEY_CALLEE "callee" /**< Configuration/JSON key 'callee'. */
#define OV_KEY_CALLER "caller" /**< Configuration/JSON key 'caller'. */
#define OV_KEY_PEER "peer" /**< Configuration/JSON key 'peer'. */
#define OV_KEY_LOCAL "local" /**< Configuration/JSON key 'local'. */

#define OV_KEY_CALL "call" /**< Configuration/JSON key 'call'. */
#define OV_KEY_CALLS "calls" /**< Configuration/JSON key 'calls'. */

#define OV_KEY_HANGUP "hangup" /**< Configuration/JSON key 'hangup'. */

#define OV_KEY_CHANNEL "channel" /**< Configuration/JSON key 'channel'. */
#define OV_KEY_PROJECT "project" /**< Configuration/JSON key 'project'. */
#define OV_KEY_PROJECTS "projects" /**< Configuration/JSON key 'projects'. */

#define OV_KEY_DETAILS "details" /**< Configuration/JSON key 'details'. */

#define OV_KEY_IN_USE "in_use" /**< Configuration/JSON key 'in_use'. */
#define OV_KEY_UNUSED "unused" /**< Configuration/JSON key 'unused'. */
#define OV_KEY_AVAILABLE "available" /**< Configuration/JSON key 'available'. */

#define OV_KEY_REQUESTS "requests" /**< Configuration/JSON key 'requests'. */
#define OV_KEY_COMMENT "comment" /**< Configuration/JSON key 'comment'. */

#define OV_KEY_SHUTDOWN "shutdown" /**< Configuration/JSON key 'shutdown'. */

#define OV_KEY_ADD "add" /**< Configuration/JSON key 'add'. */
#define OV_KEY_SET "set" /**< Configuration/JSON key 'set'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      STATE DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_STATE_KEY_NONE "none" /**< Configuration/JSON key 'none'. */
#define OV_STATE_KEY_INIT "init" /**< Configuration/JSON key 'init'. */

#define OV_STATE_KEY_IDLE "idle" /**< Configuration/JSON key 'idle'. */
#define OV_STATE_KEY_RUNNING "running" /**< Configuration/JSON key 'running'. */

#define OV_STATE_KEY_STARTING "starting" /**< Configuration/JSON key 'starting'. */
#define OV_STATE_KEY_STARTED "started" /**< Configuration/JSON key 'started'. */
#define OV_STATE_KEY_RESTARTING "restarting" /**< Configuration/JSON key 'restarting'. */

#define OV_STATE_KEY_CONCLUDING "concluding" /**< Configuration/JSON key 'concluding'. */
#define OV_STATE_KEY_COMPLETED "completed" /**< Configuration/JSON key 'completed'. */

#define OV_STATE_KEY_CLOSING "closing" /**< Configuration/JSON key 'closing'. */
#define OV_STATE_KEY_CLOSED "closed" /**< Configuration/JSON key 'closed'. */

#define OV_STATE_KEY_GATHERING "gathering" /**< Configuration/JSON key 'gathering'. */
#define OV_STATE_KEY_GATHERED "gathered" /**< Configuration/JSON key 'gathered'. */

#define OV_STATE_KEY_PROGRESS "progress" /**< Configuration/JSON key 'progress'. */
#define OV_STATE_KEY_SUCCESS "success" /**< Configuration/JSON key 'success'. */
#define OV_STATE_KEY_FAILED "failed" /**< Configuration/JSON key 'failed'. */

#define OV_STATE_KEY_FROZEN "frozen" /**< Configuration/JSON key 'frozen'. */
#define OV_STATE_KEY_WAITING "waiting" /**< Configuration/JSON key 'waiting'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      (ICE) KEY DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_FROZEN "frozen" /**< Configuration/JSON key 'frozen'. */
#define OV_KEY_WAITING "waiting" /**< Configuration/JSON key 'waiting'. */
#define OV_KEY_NEGOTIATE "negotiate" /**< Configuration/JSON key 'negotiate'. */
#define OV_KEY_CONNECTIVITY "connectivity" /**< Configuration/JSON key 'connectivity'. */
#define OV_KEY_NOMINATED "nominated" /**< Configuration/JSON key 'nominated'. */
#define OV_KEY_SELECTED "selected" /**< Configuration/JSON key 'selected'. */
#define OV_KEY_HANDSHAKED "handshaked" /**< Configuration/JSON key 'handshaked'. */
#define OV_KEY_USE "use" /**< Configuration/JSON key 'use'. */

#define OV_KEY_MAX_STREAM_CANDIDATES "max candidates per stream" /**< Configuration/JSON key 'max candidates per stream'. */

#define OV_KEY_TIEBREAKER "tiebreaker" /**< Configuration/JSON key 'tiebreaker'. */
#define OV_KEY_TIMEOUTS "timeouts" /**< Configuration/JSON key 'timeouts'. */

#define OV_KEY_ADDR "addr" /**< Configuration/JSON key 'addr'. */
#define OV_KEY_RADDR "raddr" /**< Configuration/JSON key 'raddr'. */
#define OV_KEY_RPORT "rport" /**< Configuration/JSON key 'rport'. */

#define OV_KEY_UFRAG "ufrag" /**< Configuration/JSON key 'ufrag'. */
#define OV_KEY_UPASS "upass" /**< Configuration/JSON key 'upass'. */

#define OV_KEY_HANDSHAKE_USEC "handshake (usec)" /**< Configuration/JSON key 'handshake (usec)'. */
#define OV_KEY_TRANSACTION_LIFETIME "transaction lifetime (usec)" /**< Configuration/JSON key 'transaction lifetime (usec)'. */
#define OV_KEY_CLEANUP_USEC "cleanup (usec)" /**< Configuration/JSON key 'cleanup (usec)'. */
#define OV_KEY_CONNECTIVITY_PACE "connectivity pace (usec)" /**< Configuration/JSON key 'connectivity pace (usec)'. */
#define OV_KEY_KEEPALIVE_PACE "keepalive pace (usec)" /**< Configuration/JSON key 'keepalive pace (usec)'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      HTTP KEY DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_WEBSERVER "webserver" /**< Configuration/JSON key 'webserver'. */

#define OV_KEY_HTTP "http" /**< Configuration/JSON key 'http'. */
#define OV_KEY_HTTPS "https" /**< Configuration/JSON key 'https'. */
#define OV_KEY_HTTP_MESSAGE "http message" /**< Configuration/JSON key 'http message'. */

#define OV_KEY_IP4_ONLY "ip4_only" /**< Configuration/JSON key 'ip4_only'. */
#define OV_KEY_IP4 "ip4" /**< Configuration/JSON key 'ip4'. */
#define OV_KEY_IP6 "ip6" /**< Configuration/JSON key 'ip6'. */

#define OV_KEY_SIZE "size" /**< Configuration/JSON key 'size'. */
#define OV_KEY_MAX_CACHE "max cache" /**< Configuration/JSON key 'max cache'. */

#define OV_KEY_HEADER "header" /**< Configuration/JSON key 'header'. */

#define OV_KEY_METHOD "method" /**< Configuration/JSON key 'method'. */
#define OV_KEY_LINE "line" /**< Configuration/JSON key 'line'. */
#define OV_KEY_LINES "lines" /**< Configuration/JSON key 'lines'. */

#define OV_KEY_TRANSFER "transfer" /**< Configuration/JSON key 'transfer'. */
#define OV_KEY_CHUNK "chunk" /**< Configuration/JSON key 'chunk'. */
#define OV_KEY_BODY "body" /**< Configuration/JSON key 'body': limits of a HTTP body (see ov_http_message_config). */

#define OV_KEY_MAX "max" /**< Configuration/JSON key 'max'. */
#define OV_KEY_MIN "min" /**< Configuration/JSON key 'min'. */

#define OV_KEY_CERTIFICATE "certificate" /**< Configuration/JSON key 'certificate'. */
#define OV_KEY_AUTHORITY "authority" /**< Configuration/JSON key 'authority'. */

#define OV_KEY_FILE "file" /**< Configuration/JSON key 'file'. */
#define OV_KEY_KEY "key" /**< Configuration/JSON key 'key'. */
#define OV_KEY_FUNCTIONS "functions" /**< Configuration/JSON key 'functions'. */

#define OV_KEY_CUSTOM "custom" /**< Configuration/JSON key 'custom'. */
#define OV_KEY_MODULES OV_KEY_CUSTOM /**< Configuration constant OV_KEY_MODULES. */

/*
 *      ------------------------------------------------------------------------
 *
 *      STATISTICS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_KEY_ABSOLUTE "absolute" /**< Configuration/JSON key 'absolute'. */
#define OV_KEY_TOTAL "total" /**< Configuration/JSON key 'total'. */
#define OV_KEY_FAILED "failed" /**< Configuration/JSON key 'failed'. */
#define OV_KEY_SUCCEEDED "succeeded" /**< Configuration/JSON key 'succeeded'. */

/*----------------------------------------------------------------------------*/

#define OV_KEY_LOGGING "log" /**< Configuration/JSON key 'log'. */
#define OV_KEY_LEVEL "level" /**< Configuration/JSON key 'level'. */

#define OV_KEY_SYSTEMD "systemd" /**< Configuration/JSON key 'systemd'. */

#define OV_KEY_FORMAT "format" /**< Configuration/JSON key 'format'. */

#define OV_KEY_PLAIN_TEXT "text" /**< Configuration/JSON key 'text'. */
#define OV_KEY_JSON "json" /**< Configuration/JSON key 'json'. */

#define OV_KEY_ROTATE_AFTER_MESSAGES "messages_per_file" /**< Configuration/JSON key 'messages_per_file'. */
#define OV_KEY_KEEP_FILES "num_files" /**< Configuration/JSON key 'num_files'. */

/*----------------------------------------------------------------------------*/

#define OV_KEY_NORMALIZE_INPUT "normalize_input" /**< Configuration/JSON key 'normalize_input'. */

#define OV_KEY_COMFORT_NOISE "noise" /**< Configuration/JSON key 'noise'. */
#define OV_KEY_ROOT_MIX "normalize_mixed_by_root" /**< Configuration/JSON key 'normalize_mixed_by_root'. */

#define OV_KEY_REQUEST_STEP_TIMEOUT_MSECS "request_step_msecs" /**< Configuration/JSON key 'request_step_msecs'. */
#define OV_KEY_RESPONSE_TIMEOUT_MSECS "response_msecs" /**< Configuration/JSON key 'response_msecs'. */

#define OV_KEY_MAX_FRAMES_TO_BUFFER_PER_STREAMS "frames_to_buffer_per_stream" /**< Configuration/JSON key 'frames_to_buffer_per_stream'. */

#define OV_KEY_DEVICE "device" /**< Configuration/JSON key 'device'. */

#define OV_KEY_AVERAGE_PER_SEC "average_per_sec" /**< Configuration/JSON key 'average_per_sec'. */
#define OV_KEY_COUNT "count" /**< Configuration/JSON key 'count'. */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENT KEY DEFINITIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_MAX_KEY_LENGTH 80 /**< Maximum event key length. */

#define OV_EVENT_KEY_PING "ping" /**< Ping event key. */
#define OV_EVENT_KEY_PONG "pong" /**< Pong event key. */

#define OV_EVENT_KEY_EVENT "event" /**< Top-level event name key. */

#define OV_EVENT_PARAMETER "parameter" /**< Event parameter object key. */

#define OV_EVENT_HELP "help" /**< Help event key. */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS: MINIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_REGISTER "register_service" /**< Register service event. */
#define OV_EVENT_RECONFIGURE "reconfigure"   /**< Reconfigure event. */

#define OV_EVENT_ADD_DESTINATION "add_destination"       /**< Add destination event. */
#define OV_EVENT_REMOVE_DESTINATION "remove_destination" /**< Remove destination event. */
#define OV_EVENT_LIST_DESTINATIONS "list_destinations"   /**< List destinations event. */

#define OV_EVENT_ADD_SOURCE "add_source"       /**< Add source event. */
#define OV_EVENT_REMOVE_SOURCE "remove_source" /**< Remove source event. */
#define OV_EVENT_LIST_SOURCES "list_sources"   /**< List sources event. */

#define OV_EVENT_ADD_TRANSLATION "add_stream_translation"       /**< Add stream translation event. */
#define OV_EVENT_LIST_TRANSLATIONS "list_stream_translations"   /**< List stream translations event. */
#define OV_EVENT_REMOVE_TRANSLATION "remove_stream_translation" /**< Remove stream translation event. */
#define OV_KEY_TRANSLATION "translation"                        /**< Translation parameter key. */

#define OV_EVENT_GET_CONFIGURATION "get_configuration" /**< Get configuration event. */
#define OV_EVENT_SHUTDOWN "shutdown"                   /**< Shutdown event. */

#define OV_EVENT_SET_SOURCE_VOLUME "set_source_volume" /**< Set source volume event. */

#define OV_EVENT_RECONFIGURE_ROLE "reconfigure_role" /**< Reconfigure role event. */

#define OV_EVENT_SET_VAD_PARAMETERS "set_vad_parameters" /**< Set VAD parameters event. */

#define OV_EVENT_CACHE_REPORT "cache_report" /**< Cache report event. */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS: STATISTICS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_GET_MINION_STATISTICS "get_minions_statistics" /**< Get minion statistics event. */
#define OV_EVENT_LIST_MINIONS "list_minions"                    /**< List minions event. */

#define OV_EVENT_LIST_REQUESTS "list_requests" /**< List requests event. */

#define OV_KEY_UNDERFLOWS "underflows"             /**< Underflow count key. */
#define OV_KEY_NO_DATA "no_data"                   /**< No-data count key. */
#define OV_KEY_FRAMES_PER_WRITE "frames_per_write" /**< Frames per write key. */
#define OV_KEY_PLAYBACK "playback"                 /**< Playback key. */
#define OV_KEY_PLAYBACKS "playbacks"               /**< Playbacks list key. */
#define OV_KEY_STREAM_STATE "state"                /**< Stream state key. */
#define OV_KEY_RECORD "record"                     /**< Record key. */
#define OV_KEY_RECORDING "recording"               /**< Recording key. */
#define OV_KEY_GET_RECORDING "get_recording"       /**< Get recording key. */

#define OV_EVENT_LIST_RUNNING_RECORDINGS "list_running_recordings"     /**< List running recordings event. */
#define OV_EVENT_LIST_AVAILABLE_RECORDINGS "list_available_recordings" /**< List available recordings event. */
#define OV_EVENT_LIST_RUNNING_PLAYBACKS "list_running_playbacks"       /**< List running playbacks event. */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS: LOOP RELATED
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_ACQUIRE_LOOP "acquire_loop"             /**< Acquire loop event. */
#define OV_EVENT_RELEASE_LOOP "release_loop"             /**< Release loop event. */
#define OV_EVENT_LIST_LOOPS "list_loops"                 /**< List loops event. */
#define OV_EVENT_GET_LOOP_RESOURCES "get_loop_resources" /**< Get loop resources event. */
#define OV_EVENT_GET_LOOP_STATE "get_loop_state"         /**< Get loop state event. */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS: USER RELATED
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_ACQUIRE_USER "acquire_user"             /**< Acquire user event. */
#define OV_EVENT_RELEASE_USER "release_user"             /**< Release user event. */
#define OV_EVENT_LIST_USERS "list_users"                 /**< List users event. */
#define OV_EVENT_GET_USER_RESOURCES "get_user_resources" /**< Get user resources event. */
#define OV_EVENT_GET_USER_STATE "get_user_state"         /**< Get user state event. */

#define OV_EVENT_SET_USER_EXT_MEDIA "set_user_ext_media" /**< Set user external media event. */

#define OV_EVENT_LISTEN_ON "listen_on"   /**< Enable loop listen event. */
#define OV_EVENT_LISTEN_OFF "listen_off" /**< Disable loop listen event. */

#define OV_EVENT_TALK_ON "talk_on"   /**< Enable loop talk event. */
#define OV_EVENT_TALK_OFF "talk_off" /**< Disable loop talk event. */

#define OV_EVENT_USER_SET_LOOP_VOL "user_set_loop_volume" /**< Set user loop volume event. */

#define OV_FRAME_LENGTH_USECS "frame_length_usecs" /**< Audio frame length key (microseconds). */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS: RECORDING
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_START_PLAYBACK "playback_start" /**< Start playback event. */
#define OV_EVENT_STOP_PLAYBACK "playback_stop"   /**< Stop playback event. */
#define OV_EVENT_START_RECORD "record_start"     /**< Start recording event. */
#define OV_EVENT_STOP_RECORD "record_stop"       /**< Stop recording event. */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS: NOTIFICATIONS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_NOTIFY "notify"                       /**< Generic notify event. */
#define OV_EVENT_ENTITY_LOST "entity_lost"             /**< Entity lost notification. */
#define OV_EVENT_RECORDING_STOPPED "recording_stopped" /**< Recording stopped notification. */
#define OV_EVENT_PLAYBACK_STOPPED "playback_stopped"   /**< Playback stopped notification. */

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS: OTHER
 *
 *      ------------------------------------------------------------------------
 */

#define OV_EVENT_RESET "reset" /**< Reset event. */


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_config_keys_h */
