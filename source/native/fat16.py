"""Read diagnostics and save files from the test runner's FAT16 image."""

import struct


class Fat16:
    def __init__(self, image):
        self.image = image
        mbr = self.read_at(0, 512)
        self.boot = 512 * struct.unpack_from("<I", mbr, 454)[0]
        bpb = self.read_at(self.boot, 512)
        sector, per_cluster, reserved, copies, entries = struct.unpack_from("<HBHBH", bpb, 11)
        fat_size = sector * struct.unpack_from("<H", bpb, 22)[0]
        if sector != 512 or per_cluster == 0 or fat_size == 0:
            raise ValueError("Expected the MBR-partitioned FAT16 image created by qemu-img")
        self.cluster_size = sector * per_cluster
        self.fat_offset = self.boot + sector * reserved
        self.root_offset = self.fat_offset + copies * fat_size
        self.root_size = entries * 32
        self.data_offset = self.root_offset + (self.root_size + sector - 1) // sector * sector

    def read_at(self, offset, size):
        self.image.seek(offset)
        return self.image.read(size)

    def read_cluster_chain(self, cluster, limit):
        seen = set()
        data = bytearray()
        while 2 <= cluster < 0xFFF0 and cluster not in seen and len(data) < limit:
            seen.add(cluster)
            cursor = self.data_offset + (cluster - 2) * self.cluster_size
            data.extend(self.read_at(cursor, min(self.cluster_size, limit - len(data))))
            cluster = struct.unpack("<H", self.read_at(self.fat_offset + cluster * 2, 2))[0]
        return data

    def entries(self, cluster=None):
        listing = (self.read_at(self.root_offset, self.root_size) if cluster is None
                   else self.read_cluster_chain(cluster, 2 * 1024 * 1024))
        for offset in range(0, len(listing), 32):
            row = listing[offset:offset + 32]
            if row[0] == 0:
                break
            if row[0] == 0xE5 or row[11] & 8:
                continue
            name = bytes(row[:8]).rstrip()
            extension = bytes(row[8:11]).rstrip()
            if extension:
                name += b"." + extension
            first, size = struct.unpack_from("<HI", row, 26)
            yield name, first, size

    def find_directory(self, *parts):
        cluster = None
        for part in parts:
            cluster = next((first for name, first, _ in self.entries(cluster) if name == part), None)
            if cluster is None:
                return None
        return cluster

    def journal(self):
        folder = self.find_directory(b"HALFLIFE", b"LOGS")
        if folder is None:
            return b""
        files = sorted(row for row in self.entries(folder) if row[0].endswith(b".LOG"))
        if not files:
            return b""
        _, cluster, size = files[-1]
        return self.read_cluster_chain(cluster, min(size, 8 * 1024 * 1024))
