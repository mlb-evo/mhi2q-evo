"""Bind optional service main-presentation mode to its decoder build."""
MAIN_SERVICE_MARKER = b'carplay-wireless-main-receiver=1'
PRESENTATION_SERVICE_MARKER = b'carplay-wireless-main-presentation=id59-v1'
DISPLAY_DECODER_MARKER = b'wireless-main-display=1024x480-id59-v1'
RETIRED_DECODER_MARKER = b'wireless-main-decode-only=1024x480'


def validate(service, decoder, presentation_requested):
    enabled = MAIN_SERVICE_MARKER in service
    presentation = PRESENTATION_SERVICE_MARKER in service
    if enabled and not presentation:
        raise ValueError('Main decode-only service is retired; rebuild with CARPLAY_VIDEO_MAIN=1')
    if presentation_requested != presentation:
        raise ValueError('Main presentation requires matching explicit package flag and service build')
    if presentation and not enabled:
        raise ValueError('Main presentation service has no main receiver')
    if not enabled:
        if decoder is not None:
            raise ValueError('Main decoder supplied for disabled main receiver')
        return None
    if decoder is None or decoder[:6] != b'\x7fELF\x01\x01' or decoder[18:20] != b'\x28\x00':
        raise ValueError('Main decoder must be an ARM ELF')
    if DISPLAY_DECODER_MARKER not in decoder or RETIRED_DECODER_MARKER in decoder:
        raise ValueError('Main service/decoder presentation profile mismatch')
    return 'main-mmi-display-id59-v1'
