#ifndef CM_AGENT_OWNER_H
#define CM_AGENT_OWNER_H
/* QNX name_attach ownership disappears with its process, including SIGKILL.
 * Both standalone and shared-Agent startup must claim the same name. */
#define CM_AGENT_OWNER_NAME "wcp-dsicarplay-provider"
#define CM_AGENT_OWNER_ENDPOINT "/dev/name/local/" CM_AGENT_OWNER_NAME
#endif
