#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Name the first difference between a boundary stream and another stream or a
program's output, with the calls around it. The format is in STREAM.md.

The program's output is text, one record per line, with the names the stream
uses, the arguments in hexadecimal and the rest in decimal:

    kind from to depth cpu ts9 ts7 a b c d
"""
import argparse
import collections
import struct
import sys

HEADER = struct.Struct('<8sIIQ')
REC = struct.Struct('<BBBBB3xQQIIII')
# A record as a tuple, in the order of the text format.
KIND, FROM, TO, DEPTH, CPU, TS9, TS7, A = range(8)


class Stream:
    """A binary stream."""

    def __init__(self, path):
        self.path = path
        self.file = open(path, 'rb')
        head = self.file.read(HEADER.size)
        if len(head) != HEADER.size or head[:8] != b'RCSTRM01':
            raise ValueError('%s: not a boundary stream' % path)
        _, size, names_size, self.first_frame = HEADER.unpack(head)
        if size != REC.size:
            raise ValueError('%s: records of %d bytes, this script reads %d' % (path, size, REC.size))
        kinds, tags = self.file.read(names_size).decode().splitlines()
        self.kinds, self.tags = kinds.split(' '), tags.split(' ')
        self.start = self.file.tell()

    def records(self):
        self.file.seek(self.start)
        while chunk := self.file.read(REC.size << 14):
            if len(chunk) % REC.size:
                raise ValueError('%s: ends inside a record' % self.path)
            yield from REC.iter_unpack(chunk)

    def text(self, r):
        return '%s %s %s %d %d %d %d %X %X %X %X' % (
            self.kinds[r[KIND]], self.tags[r[FROM]], self.tags[r[TO]], *r[DEPTH:A], *r[A:])


class Text:
    """A program's output, read with the names of the stream it is compared with."""

    def __init__(self, path, stream):
        self.path = path
        self.kinds = {name: i for i, name in enumerate(stream.kinds)}
        self.tags = {name: i for i, name in enumerate(stream.tags)}

    def records(self):
        with open(self.path) as f:
            for number, line in enumerate(f, 1):
                w = line.split()
                try:
                    if len(w) != 11:
                        raise ValueError
                    yield (self.kinds[w[0]], self.tags[w[1]], self.tags[w[2]], *map(int, w[3:7]),
                           *(int(x, 16) for x in w[7:]))
                except (KeyError, ValueError):
                    raise ValueError('%s:%d: expected "kind from to depth cpu ts9 ts7 a b c d", got: %s' %
                                     (self.path, number, line.strip())) from None


def numbered(source, stream, tags):
    """(index in the source, frame, record) for the records that pass the filter."""
    frame = stream.first_frame
    end_of_frame = stream.kinds.index('Frame')
    for index, r in enumerate(source.records()):
        if not tags or r[FROM] in tags or r[TO] in tags:
            yield index, frame, r
        if r[KIND] == end_of_frame:
            frame += 1


def difference(stream, other, tags=(), context=8):
    """None, or (index, frame, record or None, other record or None, open calls, records before)."""
    a, b = numbered(stream, stream, tags), numbered(other, stream, tags)
    before = collections.deque(maxlen=context)
    calls = {}   # the last record at each depth: the calls around a deeper one
    while True:
        x, y = next(a, None), next(b, None)
        if x is None and y is None:
            return None
        if x is None or y is None or x[2] != y[2]:
            index, frame, _ = x or y
            depth = (x or y)[2][DEPTH]
            return (index, frame, x and x[2], y and y[2],
                    [calls[d] for d in range(depth) if d in calls], list(before))
        calls[x[2][DEPTH]] = x[2]
        before.append(x[2])


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('stream', help='the reference stream')
    p.add_argument('other', nargs='?', help='a stream or a text file; left out, the reference is printed as text')
    p.add_argument('--tag', action='append', default=[], help='keep records from or to this device (repeatable)')
    args = p.parse_args()
    try:
        stream = Stream(args.stream)
        for t in args.tag:
            if t not in stream.tags:
                p.error('no device %s; the stream has %s' % (t, ' '.join(stream.tags)))
        tags = {stream.tags.index(t) for t in args.tag}
        if args.other is None:
            for _, _, r in numbered(stream, stream, tags):
                print(stream.text(r))
            return 0
        with open(args.other, 'rb') as f:
            binary = f.read(8) == b'RCSTRM01'
        other = Stream(args.other) if binary else Text(args.other, stream)
        if binary and (other.kinds, other.tags) != (stream.kinds, stream.tags):
            raise ValueError('the two streams use different kind or device names')
        found = difference(stream, other, tags)
    except (OSError, ValueError) as e:
        print('streamdiff.py: %s' % e, file=sys.stderr)
        return 2
    if found is None:
        print('no difference')
        return 0
    index, frame, x, y, calls, before = found
    print('first difference at record %d (frame %d)' % (index, frame))
    print('  %s: %s' % (args.stream, stream.text(x) if x else 'ends here'))
    print('  %s: %s' % (args.other, stream.text(y) if y else 'ends here'))
    for title, records in (('inside the calls', calls), ('after', before)):
        if records:
            print('%s:' % title)
            for r in records:
                print('  ' + stream.text(r))
    return 1


if __name__ == '__main__':
    sys.exit(main())
