#ifndef MFI_SAP_SESSION_HELPER_ENTRY_H
#define MFI_SAP_SESSION_HELPER_ENTRY_H
/* Runs only in a separate fd3-mapped child, never on a COMM callback. */
int mss_session_helper_entry(int argc, char **argv);
#endif
