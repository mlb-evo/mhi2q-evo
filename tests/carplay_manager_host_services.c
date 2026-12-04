/* Worker executables cannot start real firmware services on the host. */
#include "../src/carplay_manager/carplay_manager.h"
#include "carplay_manager_service_fixture.h"

static int fixture_services_start(struct cm_manager *manager) {
    (void)manager;
    return 0;
}
static void fixture_services_stop(struct cm_manager *manager) {
    (void)manager;
}
