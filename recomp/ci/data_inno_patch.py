#!/usr/bin/env python3
"""Patches innoextract 1.9 so that listing a setup (-l) also prints where every file sits:
the compressed chunk (slice, offset, size, method) and the file's place inside the chunk.
Only numbers and names are printed; no file content.

usage: data_inno_patch.py <innoextract source dir>"""
import sys
p = sys.argv[1] + "/src/cli/extract.cpp"
s = open(p).read()
a = """\t\tstream::chunk_reader::pointer chunk_source;
\t\tif((o.extract || o.test) && (chunk.first.encryption == stream::Plaintext || !password.empty())) {"""
assert s.count(a) == 1
s = s.replace(a, """\t\tstd::cout << "@@chunk first_slice=" << chunk.first.first_slice << " last_slice=" << chunk.first.last_slice
\t\t          << " data_offset=" << offsets.data_offset << " offset=" << chunk.first.offset << " size=" << chunk.first.size
\t\t          << " compression=" << int(chunk.first.compression) << " encryption=" << int(chunk.first.encryption) << std::endl;
""" + a)
a = """\t\t\tconst std::vector<output_location> & output_locations = files_for_location[location.second];
"""
assert s.count(a) == 1
s = s.replace(a, a + """\t\t\t{
\t\t\t\tstd::cout << "@@file offset=" << file.offset << " size=" << file.size << " filter=" << int(file.filter)
\t\t\t\t          << " checksum_type=" << int(file.checksum.type) << " checksum=";
\t\t\t\tstatic const char hexd[] = "0123456789abcdef";
\t\t\t\tfor(size_t ci = 0; ci < 20; ci++) {
\t\t\t\t\tunsigned char cb = static_cast<unsigned char>(file.checksum.sha1[ci]);
\t\t\t\t\tstd::cout << hexd[cb >> 4] << hexd[cb & 15];
\t\t\t\t}
\t\t\t\tstd::cout << " crc32=" << file.checksum.crc32 << " outputs=" << output_locations.size();
\t\t\t\tfor(size_t oi = 0; oi < output_locations.size(); oi++) {
\t\t\t\t\tstd::cout << " |" << output_locations[oi].first->path() << "|@" << output_locations[oi].second;
\t\t\t\t}
\t\t\t\tstd::cout << std::endl;
\t\t\t}
""")
open(p, "w").write(s)
print("patched")
