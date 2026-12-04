#!/usr/bin/env python3
"""Resolve implicit lane targets using real saved Basic node blocks.

Host-only, hash-pinned research. Native parsing receives the actual expanded
blocks; the block cache/file interface and diagnostic strings are receivers.
No route recommendation, physical lane-role assignment or live HU access.
"""
import argparse
from collections import Counter
import copy
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_psf_lanes import (
    PATHFINDER_SHA256, LANE_BASIC_SHA256, SavedELF, GeometryMachine,
    metadata, native_connectivity, connectivity, config, reserve, extension_records,
    EXT_CONNECTIVITY, SAMPLE_LEAVES_PER_GROUP,
)
from tools.firmware.inspect_p5092_psf_roads import (
    digest, header, road_indices, decompress, region, u16, u32, subrecords,
    endpoint_ids, EDGE_COUNT_OFFSET, NODE_INDEX_BITS, NODE_INDEX_MASK, HEADER_STRIDE_KEY,
)

NODE_TABLE_PROPERTY, NODE_LOCAL_OFFSET_PROPERTY = 99, 103
HEADER_FIELDS = {NODE_TABLE_PROPERTY: 0, HEADER_STRIDE_KEY: 8, NODE_LOCAL_OFFSET_PROPERTY: 14}
ATTRIBUTE_EDGE_COUNT_OFFSET = 2
NODE_OFFSET_BYTES = 2
NODE_COUNT_OFFSET = 4
NODE_PACKED_FLAG = 0x8000
NODE_PACKED_GROUP = 4
NODE_PACKED_BANK = 127
NODE_LOCAL_SHIFT = 4
NODE_FOREIGN_MASK = 15
NODE_REFERENCE_BYTES = 4
ROUTING_EDGE_TAG_MASK = 0x18000000


class NodeReferences:
    def __init__(self, basic, properties):
        if digest(basic) != LANE_BASIC_SHA256:
            raise ValueError('Changed saved Basic input')
        self.basic, self.properties = basic, properties
        self.groups = road_indices(basic)
        self.index = {entry['cluster_id']: entry for group in self.groups for entry in group['entries']}
        self.blocks, self.edge_counts = {}, {}
        self.header_config = bytearray(0x48)
        for key, offset in HEADER_FIELDS.items():
            width, value = properties[key]
            if width != 2:
                raise ValueError('Unexpected node schema property width')
            struct.pack_into('<H', self.header_config, offset, value)
        self.kinds = Counter()

    def attributes(self, cluster):
        if cluster not in self.index:
            raise ValueError('Node block absent from reviewed Basic road index')
        if cluster not in self.blocks:
            self.blocks[cluster] = decompress(self.basic, *self.index[cluster]['attributes'])
        return self.blocks[cluster]

    def endpoints(self, cluster, index):
        data = self.attributes(cluster)
        stride = self.properties[HEADER_STRIDE_KEY][1]
        if index >= data[ATTRIBUTE_EDGE_COUNT_OFFSET]:
            raise ValueError('Edge index outside node block')
        record = region(data, (u16(data, 0) & ~NODE_PACKED_FLAG) + index * stride, stride)
        return endpoint_ids(data, stride, cluster, record)

    def node_record(self, node):
        data = self.attributes(node >> NODE_INDEX_BITS)
        index = node & NODE_INDEX_MASK
        if index >= data[NODE_COUNT_OFFSET]:
            raise ValueError('Node index outside block')
        table = self.properties[NODE_TABLE_PROPERTY][1]
        if u16(data, 0) & NODE_PACKED_FLAG:
            offset = u16(data, table + index // NODE_PACKED_GROUP * NODE_OFFSET_BYTES)
            if index % NODE_PACKED_GROUP:
                delta = table + index + NODE_PACKED_BANK - index // NODE_PACKED_GROUP
                offset += region(data, delta, 1)[0]
            self.kinds['packed_nodes'] += 1
        else:
            offset = u16(data, table + index * NODE_OFFSET_BYTES)
            self.kinds['ordinary_nodes'] += 1
        return data, offset

    def target(self, node, selector):
        data, at = self.node_record(node)
        flags = region(data, at, 1)[0]
        local, foreign = flags >> NODE_LOCAL_SHIFT, flags & NODE_FOREIGN_MASK
        if not 0 <= selector < local + foreign:
            raise ValueError('Implicit selector outside incident-edge table')
        base = at + self.properties[NODE_LOCAL_OFFSET_PROPERTY][1]
        if selector < local:
            self.kinds['local_references'] += 1
            return (node & ~NODE_INDEX_MASK) | region(data, base + selector, 1)[0]
        self.kinds['foreign_references'] += 1
        return u32(data, base + local + (selector - local) * NODE_REFERENCE_BYTES)

    def resolve(self, decoded, nodes):
        result = copy.deepcopy(decoded)
        for row in result['rows']:
            selector = row.pop('implicit_selector')
            if selector is not None:
                node = nodes[0 if row['bytes_28_2c'][1] else 1]
                row['reference_words'] = [self.target(node, selector)]
                row['bytes_28_2c'][2] = 1  # Original decoder sets resolved after append.
        return result

    def check_edge(self, word):
        edge_id = word & ~ROUTING_EDGE_TAG_MASK
        cluster, index = edge_id >> NODE_INDEX_BITS, edge_id & NODE_INDEX_MASK
        if cluster not in self.index:
            return False
        if cluster not in self.edge_counts:
            geometry = decompress(self.basic, *self.index[cluster]['geometry'])
            self.edge_counts[cluster] = geometry[EDGE_COUNT_OFFSET]
        return index < self.edge_counts[cluster]


def audit(library, basic_path, report):
    elf = SavedELF(library, PATHFINDER_SHA256)
    basic = basic_path.read_bytes()
    properties, schema, _ = metadata(header(basic))
    references = NodeReferences(basic, properties)
    records = implicit = words = 0
    invalid = Counter()
    samples = []
    for group in references.groups:
        for entry in group['entries'][:SAMPLE_LEAVES_PER_GROUP]:
            cluster = entry['cluster_id']
            geometry = decompress(basic, *entry['geometry'])
            m = GeometryMachine(elf)
            base = reserve(m, geometry)
            config(m, schema, properties[HEADER_STRIDE_KEY][1])
            for index in range(geometry[EDGE_COUNT_OFFSET]):
                nodes = references.endpoints(cluster, index)
                for subindex, sub in enumerate(subrecords(geometry, schema, index)):
                    for _, kind, raw in extension_records(m, geometry, schema, sub, base):
                        if kind != EXT_CONNECTIVITY:
                            continue
                        decoded = connectivity(raw, schema)
                        host = references.resolve(decoded, nodes)
                        context = dict(header_config=references.header_config, node_ids=nodes,
                                       attributes=references.attributes)
                        native = native_connectivity(elf, raw, schema, context)
                        if native.pop('missing_implicit_cache') or native != host:
                            raise ValueError('Resolved native connection differs from Basic node reader')
                        records += 1
                        implicit += sum(row['implicit_selector'] is not None for row in decoded['rows'])
                        for row in host['rows']:
                            for word in row['reference_words']:
                                words += 1
                                if not references.check_edge(word):
                                    invalid[hex(word)] += 1
                        if len(samples) < 8:
                            samples.append(dict(cluster_id=cluster, edge_index=index,
                                                subedge_index=subindex, node_ids=nodes, native=host))
            print('Lane target audit:', cluster, records, 'records,', implicit,
                  'implicit references resolved', flush=True)
    result = dict(pathfinder_sha256=elf.sha256, basic_sha256=LANE_BASIC_SHA256,
                  native_connection_records_equal=records, implicit_references_resolved=implicit,
                  reference_words_checked=words, words_outside_reviewed_graph=dict(invalid),
                  node_access_counts=dict(references.kinds), samples=samples,
                  scope='Real Basic node blocks; native type-3 parsing and target decode. Block loading and diagnostic strings are receivers. Gate enabled in emulation only. No live manager admission, route recommendation or physical lane-role binding.')
    report.write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('library', 'basic', 'report'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    result = audit(args.library, args.basic, args.report)
    print('Resolved lane references:', result['implicit_references_resolved'],
          'outside graph:', len(result['words_outside_reviewed_graph']))


if __name__ == '__main__':
    main()
