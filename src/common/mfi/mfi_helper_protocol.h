#ifndef MFI_HELPER_PROTOCOL_H
#define MFI_HELPER_PROTOCOL_H
/* Existing private child IPC; zero status, followed by a big-endian length. */
#define MFI_HELPER_HEADER_SIZE 8
#define MFI_HELPER_LENGTH_HIGH 6
#define MFI_HELPER_LENGTH_LOW 7
#define MFI_AUTH_MAGIC "MFI1"
#define MFI_SAP_MAGIC "SAP1"
#define MFI_AUTH_CHALLENGE_SIZE 20
#define MFI_AUTH_CERTIFICATE_MAX 8192
#define MFI_AUTH_SIGNATURE_MAX 1024
#define MFI_SAP_REQUEST_SIZE 33
#define MFI_SAP_RESPONSE_MIN 40
#define MFI_SAP_RESPONSE_MAX 8192
/* Values used by the validated one-shot stock SAP exchange. */
#define MFI_SAP_REQUEST_PREFIX 1
#define MFI_SAP_CREATE_MODE 1
/* Internal deadline policy, in seconds. */
#define MFI_HELPER_TIMEOUT_SECONDS 35
#endif
