#!/usr/bin/env python3
"""Extract reviewed Baltic P450 PSF road indices; host only, no HU access.

This is a bounded, hash-pinned sample reader, not a general PSF/navigation API.
The directory-row layout is a sample observation; native ARM verifies record
selection, schema assignment and every decoded polyline, not file I/O.
"""

import argparse
from collections import defaultdict
import hashlib
import json
import lzma
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

MAP2D_SHA256 = '1e629e77c41483c9dbe0f46df691efae2ab6ee8b3bc8341007fd2d6a4747c231'
BASIC_SHA256 = 'bf8840044e723382dac7e390541311a51a318bf923c4b112b36fd26fbce11eb6'
PSF_VERSION = 60
PSF_HEADER_BYTES = 242
SAMPLE_MASTER_ROWS = 56
CLUSTER_GROUP_BITS = 3
CLUSTER_LOCAL_BITS = 21
FINAL_INDEX_GROUP = (1 << CLUSTER_GROUP_BITS) - 1
MASTER_PAGE_MAX_ROWS = 255
PAGE_DIRECTORY_ROW_BYTES = 20
PACKED_GROUP_BITS = 3
PACKED_GROUP_SIZE = 1 << PACKED_GROUP_BITS
PACKED_BASE_BANK_BYTES = 64
GEOMETRY_SCALAR_BYTES = 0x1a
FORMAT_OFFSET = 2
HEADER_SIZE_OFFSET = 6
DIRECTORY_OFFSET = 10
DIRECTORY_SIZE_OFFSET = 14
METADATA_OFFSET = 0x7a
METADATA_SIZE_OFFSET = 0x7e
SIGNATURE_OFFSET = 0x35
FILE_SIZE_OFFSET = 0x4d
FIRST_MASTER_HEADER_BYTES = 12
MASTER_COUNT_OFFSET = 8
MASTER_ROW_BYTES = 32
MASTER_ID_OFFSET = 16
ATTRIBUTES_OFFSET = 20
ATTRIBUTES_SIZE_OFFSET = 24
GEOMETRY_OFFSET = 26
GEOMETRY_SIZE_OFFSET = 30
COMPRESSION_FLAGS = 3
COMPRESSION_MASK = 3
WIDE_MASTER_FLAG = 8
NODE_INDEX_BITS = 8
NODE_INDEX_MASK = 0xff
FOREIGN_ID_BYTES = 4
MAX_BLOCK_BYTES = 1024 * 1024
LZMA_HEADER_BYTES = 13
SCALAR_TYPES = {0x200: 1, 0x400: 2, 0x600: 4}
ARRAY_TYPES = {0x900: 1, 0xb00: 2, 0xd00: 4}
HEADER_STRIDE_KEY = 1
# Property ID -> (native configuration offset, scalar width).
# Assigned by 0x290f78 / 0x291288 into the object from getter 0x27a614.
GEOMETRY_FIELDS = {
    114: (0, 2), 115: (4, 1), 116: (2, 1), 117: (3, 1),
    130: (6, 2), 131: (8, 1), 135: (9, 1), 136: (10, 1),
    141: (11, 1), 142: (12, 1), 143: (13, 1), 144: (14, 1),
    154: (15, 1), 155: (16, 1), 156: (17, 1),
}
GEOMETRY_SCHEMA_BYTES = 0x60
CLUSTER_FLAGS_OFFSET = 20
CLUSTER_SCALE_OFFSET = 21
NODE_COUNT_OFFSET = 22
EDGE_COUNT_OFFSET = 23
NODE_TABLE_OFFSET = 16
WIDE_COORDINATES = 1
PACKED_OFFSETS = 2
SUB_START_NODE = 1
SUB_END_NODE = 2
RECORD_ID_PRESENT = 0x40
RECORD_INDIRECT = 0x80
START_FOREIGN_NODE = 0x40
END_FOREIGN_NODE = 0x80
ATTRIBUTE_NODE_FLAGS = 4
ATTRIBUTE_START_NODE = 5
ATTRIBUTE_END_NODE = 6
ATTRIBUTE_OFFSET_MASK = 0x7fff
# Geometry-entry category, consumed by 0x99e86c then KDK 0xad99cc.
ROAD_CATEGORY_MASK = 0x07
UNKNOWN_ROAD_CATEGORY = 0x07
KDK_UNKNOWN_ROAD_CLASS = 0xff
KDK_ROAD_CLASS_NAMES = ('Motorway', 'Dualcarriageway', 'Expressway', 'CountryRoad',
                        'UrbanRoad', 'Pedestrianzone', 'Footway')


def u16(data, offset):
    return struct.unpack_from('<H', data, offset)[0]


def u32(data, offset):
    return struct.unpack_from('<I', data, offset)[0]


def region(data, offset, size):
    if offset < 0 or size < 0 or offset + size > len(data):
        raise ValueError('PSF byte range outside file/block')
    return data[offset:offset + size]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def header(data):
    if u32(data, FORMAT_OFFSET) != PSF_VERSION:
        raise ValueError('Unsupported PSF format')
    if u32(data, HEADER_SIZE_OFFSET) != PSF_HEADER_BYTES or u32(data, FILE_SIZE_OFFSET) != len(data):
        raise ValueError('Unsupported PSF header/size')
    start, size = u32(data, METADATA_OFFSET), u32(data, METADATA_SIZE_OFFSET)
    if start + size != u32(data, SIGNATURE_OFFSET):
        raise ValueError('Noncontiguous sample metadata/signature')
    return region(data, start, size)


def scalar_prefix(data):
    """Read the scalar/array metadata prefix through all required geometry keys."""
    required = set(GEOMETRY_FIELDS) | {HEADER_STRIDE_KEY}
    scalars = {}
    offset = 0
    while not required <= scalars.keys():
        key, kind = struct.unpack('<HH', region(data, offset, 4))
        offset += 4
        if kind in SCALAR_TYPES:
            size = SCALAR_TYPES[kind]
            if key in scalars:
                raise ValueError('Repeated scalar property')
            scalars[key] = (size, int.from_bytes(region(data, offset, size), 'little'))
        elif kind in ARRAY_TYPES:
            count = u16(data, offset)
            offset += 2
            size = count * ARRAY_TYPES[kind]
            region(data, offset, size)
        else:
            raise ValueError('Unsupported metadata type before required fields: %#x' % kind)
        offset += size
    return scalars


def geometry_schema(properties):
    schema = bytearray(GEOMETRY_SCHEMA_BYTES)
    for key, (offset, width) in GEOMETRY_FIELDS.items():
        actual_width, value = properties[key]
        if width != actual_width:
            raise ValueError('Wrong geometry property type')
        schema[offset:offset + width] = value.to_bytes(width, 'little')
    return bytes(schema)


def decompress(data, offset, size):
    packed = region(data, offset, size)
    if len(packed) < LZMA_HEADER_BYTES:
        raise ValueError('Truncated LZMA block')
    expected = int.from_bytes(packed[5:LZMA_HEADER_BYTES], 'little')
    if not 0 < expected <= MAX_BLOCK_BYTES:
        raise ValueError('Unsupported expanded block size')
    decoder = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE, memlimit=8 * MAX_BLOCK_BYTES)
    result = decoder.decompress(packed, max_length=expected + 1)
    if len(result) != expected or not decoder.eof or decoder.unused_data:
        raise ValueError('LZMA block size/consumption mismatch')
    return result


def geometry_entry_offset(data, schema, index):
    table = u16(schema, 0)
    if data[CLUSTER_FLAGS_OFFSET] & PACKED_OFFSETS:
        group, within = divmod(index, PACKED_GROUP_SIZE)
        start = u16(data, table + group * 2)
        if within:
            start += region(data, table + PACKED_BASE_BANK_BYTES + group * (PACKED_GROUP_SIZE - 1) + within - 1, 1)[0]
        start &= 0xffff
    else:
        start = u16(data, table + index * 2)
    region(data, start, 2)
    return start


def road_style(data, schema, index):
    """Reviewed P5092 category -> KDK XML index; unknown stays explicit."""
    start = geometry_entry_offset(data, schema, index)
    category = data[start] & ROAD_CATEGORY_MASK
    road_class = category if category != UNKNOWN_ROAD_CATEGORY else KDK_UNKNOWN_ROAD_CLASS
    return {'geometry_entry_offset': start, 'psf_category': category,
            'kdk_road_class': road_class,
            'kdk_road_class_name': KDK_ROAD_CLASS_NAMES[road_class]
            if road_class != KDK_UNKNOWN_ROAD_CLASS else None}


def subrecords(data, schema, index):
    coordinate_bytes = 8 if data[CLUSTER_FLAGS_OFFSET] & WIDE_COORDINATES else 4
    start = geometry_entry_offset(data, schema, index)
    flags, count = region(data, start, 2)
    if flags & RECORD_INDIRECT:
        cursor = start + data[start + schema[4]]
    else:
        mode_size = {0: 0, 1: 1, 2: 4, 3: 0}[(flags >> 4) & 3]
        cursor = start + schema[4] + mode_size + (4 if flags & RECORD_ID_PRESENT else 0)
    records = []
    for index_in_chain in range(count):
        record_flags, extension, points = region(data, cursor, 3)
        size = schema[9] + schema[10] * points
        size += 0 if record_flags & SUB_START_NODE else coordinate_bytes
        size += 0 if record_flags & SUB_END_NODE else coordinate_bytes
        region(data, cursor, size)
        records.append(cursor)
        if index_in_chain + 1 < count:
            if extension & RECORD_INDIRECT:
                size += 2 + u16(data, cursor + size)
            region(data, cursor, size)
            cursor += size
    if not records:
        raise ValueError('Empty road geometry')
    return records


def decode_node(data, schema, index):
    if index >= data[NODE_COUNT_OFFSET]:
        raise ValueError('Node outside local cluster')
    wide = bool(data[CLUSTER_FLAGS_OFFSET] & WIDE_COORDINATES)
    offset = u16(data, NODE_TABLE_OFFSET) + index * schema[3 if wide else 2]
    dx, dy = struct.unpack('<II' if wide else '<HH', region(data, offset + 1, 8 if wide else 4))
    x, y = struct.unpack_from('<ii', data)
    step = data[CLUSTER_SCALE_OFFSET]
    return [x + dx * step, y + dy * step]


def decode_part(data, schema, record, attributes):
    flags, _, count = region(data, record, 3)
    extra = record + schema[9] + count * schema[10]
    ox, oy = struct.unpack_from('<ii', data)
    step = data[CLUSTER_SCALE_OFFSET]

    coordinate_bytes = 8 if data[CLUSTER_FLAGS_OFFSET] & WIDE_COORDINATES else 4

    def explicit(offset):
        dx, dy = struct.unpack('<II' if coordinate_bytes == 8 else '<HH',
                               region(data, offset, coordinate_bytes))
        return [ox + dx * step, oy + dy * step]

    if flags & SUB_START_NODE:
        start = decode_node(data, schema, attributes[ATTRIBUTE_START_NODE])
    else:
        start = explicit(extra)
        extra += coordinate_bytes
    points = [start]
    x, y = start
    for index in range(count):
        dx, dy = struct.unpack('<bb', region(data, record + schema[9] + index * schema[10], 2))
        x += dx * step
        y += dy * step
        points.append([x, y])
    end = (decode_node(data, schema, attributes[ATTRIBUTE_END_NODE])
           if flags & SUB_END_NODE else explicit(extra))
    return points + [end]


def load_package(map2d):
    manifest_path = map2d.parent / 'content.pkg'
    manifest = json.loads(manifest_path.read_text())
    if manifest['PSF_Detailed_Version'] != '60DREID4ADAS7':
        raise ValueError('Unexpected detailed PSF version')
    basic_entry = next(item for item in manifest['file'] if item['name'] == 'BalticStates_Basic.psf')
    basic_path = (map2d.parent / basic_entry['source'] / basic_entry['name']).resolve()
    basic = basic_path.read_bytes()
    map_data = map2d.read_bytes()
    if digest(map_data) != MAP2D_SHA256 or digest(basic) != BASIC_SHA256:
        raise ValueError('This bounded reader supports only the reviewed Baltic P450 sample')
    for path, data in ((map2d, map_data), (basic_path, basic)):
        item = next(item for item in manifest['file'] if item['name'] == path.name)
        checksum = item['checksum']
        if item['filesize'] != len(data) or region(data, checksum['offset'], checksum['size']).hex() != checksum['value']:
            raise ValueError('Manifest size/checksum bytes mismatch')
        header(data)
    if (u32(basic, DIRECTORY_OFFSET) + u32(basic, DIRECTORY_SIZE_OFFSET)
            != u32(basic, METADATA_OFFSET)):
        raise ValueError('Unexpected basic directory/metadata boundary')
    properties = scalar_prefix(header(basic))
    schema = geometry_schema(properties)
    return basic_path, basic, properties, schema


def master_row(basic, offset):
    row = region(basic, offset, MASTER_ROW_BYTES)
    flags = row[MASTER_ID_OFFSET + 3]
    if flags & COMPRESSION_MASK != COMPRESSION_FLAGS or flags & ~(COMPRESSION_MASK | WIDE_MASTER_FLAG):
        raise ValueError('Unsupported master compression flags')
    xmin, ymax, xmax, ymin = struct.unpack_from('<4i', row)
    if xmin > xmax or ymin > ymax:
        raise ValueError('Invalid master bounds')
    return {'cluster_id': int.from_bytes(row[MASTER_ID_OFFSET:MASTER_ID_OFFSET + 3], 'little'),
            'bounds': [xmin, ymin, xmax, ymax], 'flags': flags,
            'attributes': [u32(row, ATTRIBUTES_OFFSET), u16(row, ATTRIBUTES_SIZE_OFFSET)],
            'geometry': [u32(row, GEOMETRY_OFFSET), u16(row, GEOMETRY_SIZE_OFFSET)]}


def road_indices(basic):
    """Read linked pages and page bounds of the reviewed Basic road prelude.

    The group is the high three bits of the 24-bit cluster ID. No road-class,
    detail-level or routing meaning is assigned to that field here.
    """
    cursor = u32(basic, HEADER_SIZE_OFFSET)
    groups, all_ids, visited = [], set(), set()
    previous_group = -1
    while previous_group < FINAL_INDEX_GROUP:
        root, previous_page = cursor, 0
        pages, entries = [], []
        while True:
            if cursor in visited:
                raise ValueError('Cyclic/reused master page')
            visited.add(cursor)
            next_page, back, count = struct.unpack('<III', region(basic, cursor, FIRST_MASTER_HEADER_BYTES))
            if back != previous_page or not 0 < count <= MASTER_PAGE_MAX_ROWS:
                raise ValueError('Invalid master page link/count')
            page_rows = [master_row(basic, cursor + FIRST_MASTER_HEADER_BYTES + i * MASTER_ROW_BYTES)
                         for i in range(count)]
            pages.append({'offset': cursor, 'entries': page_rows})
            entries.extend(page_rows)
            end = cursor + FIRST_MASTER_HEADER_BYTES + count * MASTER_ROW_BYTES
            if next_page == 0:
                break
            if next_page != end:
                raise ValueError('Noncontiguous master page chain')
            previous_page, cursor = cursor, next_page
        identifiers = [entry['cluster_id'] for entry in entries]
        group_ids = {identifier >> CLUSTER_LOCAL_BITS for identifier in identifiers}
        if len(group_ids) != 1 or len(set(identifiers)) != len(identifiers) or all_ids.intersection(identifiers):
            raise ValueError('Repeated or mixed master group IDs')
        group = group_ids.pop()
        if group <= previous_group:
            raise ValueError('Unordered master groups')
        previous_group = group
        all_ids.update(identifiers)
        if len(pages) > 1:
            if u32(basic, end) != len(pages):
                raise ValueError('Wrong page-directory count')
            end += 4
            for page in pages:
                xmin, ymax, xmax, ymin, pointer = struct.unpack('<4iI', region(basic, end, PAGE_DIRECTORY_ROW_BYTES))
                if pointer != page['offset']:
                    raise ValueError('Page-directory pointer mismatch')
                if any(not xmin <= e['bounds'][0] <= e['bounds'][2] <= xmax
                       or not ymin <= e['bounds'][1] <= e['bounds'][3] <= ymax for e in page['entries']):
                    raise ValueError('Page-directory bounds omit a child record')
                end += PAGE_DIRECTORY_ROW_BYTES
        for entry in entries:
            for key in ('attributes', 'geometry'):
                offset, size = entry[key]
                region(basic, offset, size)
                if size == 0 or offset < end:
                    raise ValueError('Road payload overlaps its index')
        groups.append({'group': group, 'root': root, 'end': end,
                       'pages': [page['offset'] for page in pages], 'entries': entries})
        cursor = end
    if any(entry[key][0] < cursor for group in groups for entry in group['entries']
           for key in ('attributes', 'geometry')):
        raise ValueError('Road payload overlaps the complete index prelude')
    return groups


def master_index(basic):
    first = road_indices(basic)[0]['entries']
    if len(first) != SAMPLE_MASTER_ROWS:
        raise ValueError('Unexpected first master-cluster index')
    return first


def query_clusters(index, bounds):
    """Inclusive AABB query in raw PSF coordinates; no native route policy."""
    if len(bounds) != 4 or any(type(value) is not int or not -(1 << 31) <= value < (1 << 31) for value in bounds):
        raise ValueError('Query requires four signed 32-bit PSF coordinates')
    xmin, ymin, xmax, ymax = bounds
    if xmin > xmax or ymin > ymax:
        raise ValueError('Inverted query bounds')
    return [entry for entry in index
            if entry['bounds'][0] <= xmax and entry['bounds'][2] >= xmin
            and entry['bounds'][1] <= ymax and entry['bounds'][3] >= ymin]


def endpoint_ids(attributes, stride, cluster_id, record):
    table = (u16(attributes, 0) & ATTRIBUTE_OFFSET_MASK) + attributes[2] * stride
    table += table & 1  # Native 0x152b5d0 aligns to a halfword boundary.
    result = []
    for mask, offset in ((START_FOREIGN_NODE, ATTRIBUTE_START_NODE),
                         (END_FOREIGN_NODE, ATTRIBUTE_END_NODE)):
        if record[ATTRIBUTE_NODE_FLAGS] & mask:
            node = u32(region(attributes, table + record[offset] * FOREIGN_ID_BYTES, FOREIGN_ID_BYTES), 0)
        else:
            node = (cluster_id << NODE_INDEX_BITS) | record[offset]
        result.append(node)
    return result


def extract_leaf(basic, basic_path, properties, schema, entry):
    cluster_id = entry['cluster_id']
    attr_offset, attr_size = entry['attributes']
    geo_offset, geo_size = entry['geometry']
    attributes = decompress(basic, attr_offset, attr_size)
    geometry = decompress(basic, geo_offset, geo_size)
    stride_width, stride = properties[HEADER_STRIDE_KEY]
    if stride_width != 2 or stride < ATTRIBUTE_END_NODE + 1:
        raise ValueError('Unexpected attribute record stride')
    count = geometry[EDGE_COUNT_OFFSET]
    if attributes[2] != count:
        raise ValueError('Attribute/geometry road count mismatch')
    attr_start = u16(attributes, 0) & ATTRIBUTE_OFFSET_MASK
    edges = []
    incident = defaultdict(list)
    for index in range(count):
        attr = region(attributes, attr_start + index * stride, stride)
        records = subrecords(geometry, schema, index)
        parts = [decode_part(geometry, schema, offset, attr) for offset in records]
        if any(a[-1] != b[0] for a, b in zip(parts, parts[1:])):
            raise ValueError('Disconnected subedge chain')
        points = parts[0] + [point for part in parts[1:] for point in part[1:]]
        nodes = [None if attr[ATTRIBUTE_NODE_FLAGS] & mask else attr[offset]
                 for mask, offset in ((START_FOREIGN_NODE, ATTRIBUTE_START_NODE),
                                      (END_FOREIGN_NODE, ATTRIBUTE_END_NODE))]
        for node in nodes:
            if node is not None:
                incident[node].append(index)
        edges.append({'index': index, 'edge_id': (cluster_id << NODE_INDEX_BITS) | index,
                      'node_ids': endpoint_ids(attributes, stride, cluster_id, attr),
                      'local_nodes': nodes, 'attributes_hex': attr.hex(),
                      'road_style': road_style(geometry, schema, index),
                      'subrecord_offsets': records, 'points': points})
    junctions = [{'node': node, 'edges': ids, 'point': decode_node(geometry, schema, node)}
                 for node, ids in sorted(incident.items()) if len(ids) >= 3]
    report = {'source': str(basic_path), 'sha256': BASIC_SHA256,
              'map2d_sha256': MAP2D_SHA256, 'psf_version': PSF_VERSION,
              'scope': 'One indexed leaf; raw PSF coordinates and KDK class; no route selection, lane count or elevations.',
              'bounds': entry['bounds'], 'coordinate_width': 4 if geometry[CLUSTER_FLAGS_OFFSET] & WIDE_COORDINATES else 2,
              'cluster_id': cluster_id,
              'blocks': {'attributes': [attr_offset, attr_size, len(attributes)],
                         'geometry': [geo_offset, geo_size, len(geometry)]},
              'edge_count': count, 'point_count': sum(len(e['points']) for e in edges),
              'subedge_count': sum(len(e['subrecord_offsets']) for e in edges),
              'node_points': [decode_node(geometry, schema, i) for i in range(geometry[NODE_COUNT_OFFSET])],
              'junctions': junctions, 'edges': edges}
    return report, attributes, geometry


def stitch_network(reports):
    """Resolve full node IDs within this index, keeping outside references explicit."""
    by_cluster = {report['cluster_id']: report for report in reports}
    incident = defaultdict(list)
    foreign = []
    unresolved = []
    for report in reports:
        for edge in report['edges']:
            for endpoint, node_id in enumerate(edge['node_ids']):
                incident[node_id].append(edge['edge_id'])
                target = by_cluster.get(node_id >> NODE_INDEX_BITS)
                if target is None:
                    unresolved.append({'edge_id': edge['edge_id'], 'endpoint': endpoint, 'node_id': node_id})
                    continue
                node_index = node_id & NODE_INDEX_MASK
                if node_index >= len(target['node_points']):
                    raise ValueError('Resolved node index outside target cluster')
                point = edge['points'][0 if endpoint == 0 else -1]
                if point != target['node_points'][node_index]:
                    raise ValueError('Polyline endpoint differs from canonical target node')
                if target['cluster_id'] != report['cluster_id']:
                    foreign.append({'edge_id': edge['edge_id'], 'endpoint': endpoint,
                                    'node_id': node_id, 'point': point})
    junctions = []
    for node_id, edges in sorted(incident.items()):
        if len(edges) < 3:
            continue
        target = by_cluster.get(node_id >> NODE_INDEX_BITS)
        if target is not None:
            junctions.append({'node_id': node_id,
                              'point': target['node_points'][node_id & NODE_INDEX_MASK],
                              'edges': edges})
    return {'scope': 'First 56-entry index only; unresolved IDs are outside this index.',
            'cluster_count': len(reports), 'edge_count': sum(r['edge_count'] for r in reports),
            'point_count': sum(r['point_count'] for r in reports),
            'subedge_count': sum(r['subedge_count'] for r in reports),
            'wide_cluster_count': sum(r['coordinate_width'] == 4 for r in reports),
            'junction_count': len(junctions), 'junctions': junctions,
            'resolved_foreign_endpoints': foreign, 'unresolved_endpoints': unresolved}


def verify_index_queries(index, reports, network):
    """Check point/area selection and actual coverage without a native query mock."""
    by_cluster = {entry['cluster_id']: entry for entry in index}
    checked_points = 0
    for report in reports:
        bounds = by_cluster[report['cluster_id']]['bounds']
        for edge in report['edges']:
            for point in edge['points']:
                if not bounds[0] <= point[0] <= bounds[2] or not bounds[1] <= point[1] <= bounds[3]:
                    raise ValueError('Decoded point outside its master-index bounds')
                checked_points += 1
    cross_queries = []
    for link in network['resolved_foreign_endpoints']:
        x, y = link['point']
        candidates = query_clusters(index, [x, y, x, y])
        ids = [entry['cluster_id'] for entry in candidates]
        source = link['edge_id'] >> NODE_INDEX_BITS
        target = link['node_id'] >> NODE_INDEX_BITS
        if source not in ids or target not in ids:
            raise ValueError('Boundary point query omitted one of its clusters')
        cross_queries.append({'point': [x, y], 'source': source, 'target': target, 'candidates': ids})
    return {'scope': 'Host AABB search of the reviewed first index; not the native spatial API.',
            'points_inside_own_bounds': checked_points,
            'cross_cluster_point_queries': len(cross_queries),
            'queries': cross_queries}


def preview(report):
    chosen = max(report['junctions'], key=lambda junction:
                 sum(len(report['edges'][index]['points']) for index in junction['edges']))
    selected = [report['edges'][index] for index in chosen['edges']]
    px, py = chosen['point']
    extent = max(abs(p[axis] - chosen['point'][axis]) for edge in selected for p in edge['points'] for axis in (0, 1))
    radius = min(extent * 1.15, 250)
    scale = 240 / max(radius, 1)
    def xy(point):
        return 320 + (point[0] - px) * scale, 300 - (point[1] - py) * scale
    elements = ['<svg xmlns="http://www.w3.org/2000/svg" width="640" height="620" viewBox="0 0 640 620">',
                '<rect width="640" height="620" fill="#f4f5f7"/>',
                '<defs><clipPath id="map"><rect x="30" y="60" width="580" height="500"/></clipPath></defs>',
                '<text x="30" y="32" font-family="sans-serif" font-size="19">Original PSF road geometry</text>',
                '<g clip-path="url(#map)">']
    for edge in report['edges'] + selected:
        highlight = edge in selected
        points = ' '.join('%.2f,%.2f' % xy(point) for point in edge['points'])
        elements.append('<polyline points="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linejoin="round" stroke-linecap="round"/>' %
                        (points, edge.get('colour', '#2274b5') if highlight else '#c7cdd4', 7 if highlight else 3))
    for edge in selected:
        for point in edge['points']:
            x, y = xy(point)
            elements.append('<circle cx="%.2f" cy="%.2f" r="3" fill="#183c58"/>' % (x, y))
    elements += ['</g>', '<circle cx="320" cy="300" r="7" fill="#e67c39"/>',
                 '<text x="30" y="585" font-family="sans-serif" font-size="16">Node %d | edges %s</text>' % (chosen['node'], ', '.join(map(str, chosen['edges']))),
                 '<text x="30" y="608" font-family="sans-serif" font-size="12">Map points; uniform inspection strokes. No maneuver or stock styling applied.</text>', '</svg>']
    return '\n'.join(elements)


def boundary_preview(reports, network):
    link = network['resolved_foreign_endpoints'][0]
    source = link['edge_id'] >> NODE_INDEX_BITS
    target = link['node_id'] >> NODE_INDEX_BITS
    edges = [dict(edge) for report in reports if report['cluster_id'] in (source, target)
             for edge in report['edges']]
    selected = []
    for index, edge in enumerate(edges):
        if link['node_id'] in edge['node_ids']:
            selected.append(index)
            edge['colour'] = '#2274b5' if edge['edge_id'] >> NODE_INDEX_BITS == source else '#21855c'
    fragment = {'edges': edges, 'junctions': [{'node': link['node_id'], 'edges': selected,
                                            'point': link['point']}]}
    svg = preview(fragment)
    caption = 'Boundary node 0x%x | clusters 0x%x / 0x%x' % (link['node_id'], source, target)
    start, end = svg.index('Node '), svg.index('</text>', svg.index('Node '))
    return svg[:start] + caption + svg[end:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('map2d', type=Path)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    from tools.firmware.verify_p5092_psf_roads import verify
    basic_path, basic, properties, schema = load_package(args.map2d)
    index = master_index(basic)
    reports, checks = [], []
    for entry in index:
        report, attributes, geometry = extract_leaf(basic, basic_path, properties, schema, entry)
        checks.append(verify(args.pathfinder, report, properties, schema, attributes, geometry, basic))
        reports.append(report)
    network = stitch_network(reports)
    queries = verify_index_queries(index, reports, network)
    counters = ('lzma_blocks_equal', 'attribute_records_equal', 'subedge_records_equal',
                'endpoint_ids_equal', 'polyline_points_equal')
    verification = {key: sum(check[key] for check in checks) for key in counters}
    verification['clusters'] = checks
    verification['index_queries'] = queries
    args.output.mkdir(parents=True, exist_ok=True)
    artifacts = {'roads.json': reports[0], 'index.json': index,
                 'network.json': {'summary': network, 'clusters': reports},
                 'verification.json': verification}
    for name, value in artifacts.items():
        (args.output / name).write_text(json.dumps(value, indent=2) + '\n')
    (args.output / 'junction.svg').write_text(preview(reports[0]) + '\n')
    (args.output / 'boundary.svg').write_text(boundary_preview(reports, network) + '\n')
    print(json.dumps({key: network[key] for key in ('cluster_count', 'wide_cluster_count',
                                                  'edge_count', 'subedge_count', 'point_count',
                                                  'junction_count')}))
    print(json.dumps({key: verification[key] for key in counters}))
    print(json.dumps({'resolved_foreign_endpoints': len(network['resolved_foreign_endpoints']),
                      'unresolved_endpoints': len(network['unresolved_endpoints']),
                      'cross_cluster_point_queries': queries['cross_cluster_point_queries']}))


if __name__ == '__main__':
    main()
