// SPDX-License-Identifier: AGPL-3.0-only
import java.nio.file.Path
import java.security.MessageDigest
import java.util.HexFormat
import qupath.lib.images.servers.openslide.OpenslideServerBuilder
import qupath.lib.io.GsonTools
import qupath.lib.regions.RegionRequest

def slide = Path.of(args[0]).toUri()
def regions = [[404, 694, 0, 64, 48], [0, 0, 0, 64, 48], [4208, 5888, 0, 64, 48],
               [400, 688, 2, 64, 48], [384, 672, 5, 32, 24], [600, 128, 1, 64, 48]]
try (def server = new OpenslideServerBuilder().buildServer(slide)) {
    def results = regions.collect { crop ->
        def (x,y,level,w,h) = crop
        int step = 1 << level
        def tile = server.readRegion(RegionRequest.createInstance(server.getPath(), step, x, y, w*step, h*step))
        assert tile.width == w && tile.height == h
        def bytes = new ByteArrayOutputStream()
        for (int row = 0; row < h; ++row) {
            for (int col = 0; col < w; ++col) {
                int rgb = tile.getRGB(col,row)
                bytes.write(rgb >> 16)
                bytes.write(rgb >> 8)
                bytes.write(rgb)
            }
        }
        [region: crop, unique_values: bytes.toByteArray().toSet().size(),
         rgb_sha256: HexFormat.of().formatHex(MessageDigest.getInstance('SHA-256').digest(bytes.toByteArray()))]
    }
    java.nio.file.Files.writeString(Path.of(args[1]), GsonTools.getInstance(true).toJson(results) + '\n')
}
