"""Host adapter for the hash-pinned stock geographic/Mercator conversion.

Constants are read from the saved firmware. This is not EPSG:3857: the native
spherical radius is 6,371,000 and its angular constants have their own rounding.
"""

import math
import struct

from tools.firmware.emulate_p5092_kdk_input import MEMORY, PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine
from tools.firmware.inspect_p5092_wireless_path import SavedELF

FORWARD = 0x7ca948
INVERSE = 0x7cac38
TAN = 0x6f410
LOG = 0x6eca8
EXP = 0x6f1c4
ATAN = 0x6ff20
SIN_PHASE = 0x6ff98
INPUT = MEMORY + 0x1000
OUTPUT = MEMORY + 0x2000
CONSTANT_ADDRESSES = {
    'longitude_scale': 0x7caa58, 'quarter_pi': 0x7caa60,
    'half_degree_radians': 0x7caa68, 'radius': 0x7caa70,
    'degree_radians': 0x7caa78, 'inverse_degrees': 0x7cac90,
    'inverse_radius': 0x7cac98, 'inverse_double_degrees': 0x7cacb0,
}


def constants(elf):
    return {key: struct.unpack('<d', elf.read(address, 8))[0]
            for key, address in CONSTANT_ADDRESSES.items()}


def rounded_integer(value):
    return math.trunc(value + 0.5 if value > 0 else value - 0.5)


def geographic_to_psf(longitude, latitude, values):
    if (not math.isfinite(longitude) or not math.isfinite(latitude)
            or not -180 <= longitude <= 180 or not -90 < latitude < 90):
        raise ValueError('Expected finite longitude/latitude in geographic degree ranges')
    x = longitude * values['longitude_scale']
    tangent = math.tan(values['quarter_pi'] + latitude * values['half_degree_radians'])
    if tangent <= 0:
        raise ValueError('Point outside supported projection domain')
    y = math.log(tangent) * values['radius']
    result = [rounded_integer(x), rounded_integer(y)]
    if any(not -(1 << 31) <= coordinate < (1 << 31) for coordinate in result):
        raise ValueError('Projected point outside the signed native integer range')
    return result


def psf_to_geographic(x, y, values):
    if any(type(value) is not int or not -(1 << 31) <= value < (1 << 31) for value in (x, y)):
        raise ValueError('Expected signed 32-bit PSF coordinates')
    longitude = (x * values['inverse_degrees']) * values['inverse_radius']
    latitude = (math.atan(math.exp(y / values['radius'])) - values['quarter_pi']) * values['inverse_double_degrees']
    return [longitude, latitude]


def verify_coordinates(pathfinder, cases):
    elf = SavedELF(pathfinder, PATHFINDER_SHA256)
    if elf.word(FORWARD) != 0xe92d4070 or elf.word(INVERSE) != 0xe92d4010:
        raise ValueError('Changed stock projection entry')
    values = constants(elf)
    machine = GeometryMachine(elf)

    def unary(function):
        value = struct.unpack('<d', struct.pack('<II', *machine.args()[:2]))[0]
        lo, hi = struct.unpack('<II', struct.pack('<d', function(value)))
        machine.u.reg_write(machine.regs[1], hi)
        machine.ret(lo)

    for address, function in ((TAN, math.tan), (EXP, math.exp), (ATAN, math.atan)):
        machine.mocks[address] = lambda function=function: unary(function)

    def logarithm():
        if machine.args()[2] != 0:
            raise ValueError('Unsupported stock _Log exponent')
        unary(math.log)

    machine.mocks[LOG] = logarithm
    machine.mocks[SIN_PHASE] = lambda: unary({0: math.sin, 1: math.cos}[machine.args()[2]])
    records = []
    half_cases = [(sign * (integer + 0.5) / values['longitude_scale'], 0)
                  for integer in (0, 1, 2, 3) for sign in (-1, 1)]
    for longitude, latitude in list(cases) + half_cases:
        machine.u.mem_write(INPUT, struct.pack('<dd', longitude, latitude))
        machine.execute(FORWARD, OUTPUT, INPUT)
        native = list(struct.unpack('<ii', machine.u.mem_read(OUTPUT, 8)))
        expected = geographic_to_psf(longitude, latitude, values)
        if native != expected:
            raise ValueError('Native/host projection mismatch')
        machine.u.mem_write(INPUT, struct.pack('<dd', *native))
        machine.execute(INVERSE, OUTPUT, INPUT)
        inverse = list(struct.unpack('<dd', machine.u.mem_read(OUTPUT, 16)))
        host_inverse = psf_to_geographic(*native, values)
        if max(abs(a - b) for a, b in zip(inverse, host_inverse)) > 1e-12:
            raise ValueError('Native/host inverse projection mismatch')
        records.append({'geographic': [longitude, latitude], 'psf': native, 'inverse': inverse})
    return values, {'pathfinder_sha256': elf.sha256, 'cases': records, 'constants': values,
                    'scope': 'Stock forward/inverse functions; host C math imports, no navigation process.'}
