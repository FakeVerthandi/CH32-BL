/* Minimal CH585 USBHS OTA demo APP.  Uses the same WinUSB OTA1 service
 * handshake as the CH32V307/CH32V467 reference APPs.  This demo confirms the
 * trial image immediately after reaching main(); real products should move
 * Ota_ConfirmBootIfTrial() behind their own self-test checkpoint. */
#include "CH58x_common.h"
#include "ota_service.h"

int main(void)
{
    OtaUsb_Init();

    for (;;) {
        OtaUsb_Poll();
    }
}
