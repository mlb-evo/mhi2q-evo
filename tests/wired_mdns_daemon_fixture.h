/* Compile-time host paths only. Never selected by a production build. */
#define WIRED_MDNS_DAEMON "build/wired-sap-host/mdns-daemon-fixture"
#define WIRED_MDNS_RUNTIME "build/wired-sap-host/mdns-runtime"
#define WIRED_MDNS_PIDFILE WIRED_MDNS_RUNTIME "/mdnsd.pid"
#define WIRED_MDNS_SOCKET WIRED_MDNS_RUNTIME "/no-socket"
