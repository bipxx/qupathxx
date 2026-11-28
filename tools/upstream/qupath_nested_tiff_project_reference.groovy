// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import java.security.MessageDigest
import java.util.HexFormat
import qupath.lib.images.ImageData
import qupath.lib.images.servers.FlippedImageServer.Flip
import qupath.lib.images.servers.ImageServerProvider
import qupath.lib.images.servers.RotatedImageServer.Rotation
import qupath.lib.images.servers.TransformedServerBuilder
import qupath.lib.io.GsonTools
import qupath.lib.objects.PathObjects
import qupath.lib.projects.Projects
import qupath.lib.regions.ImagePlane
import qupath.lib.regions.RegionRequest
import qupath.lib.roi.ROIs

def output = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def project = Projects.createProject(Files.createDirectory(output.resolve('project')).toFile(), BufferedImage.class)
def cases = [
    [Rotation.ROTATE_90, Flip.HORIZONTAL],
    [Flip.HORIZONTAL, Rotation.ROTATE_90],
    [Rotation.ROTATE_90, Flip.HORIZONTAL, Rotation.ROTATE_90],
    [Rotation.ROTATE_90, Rotation.ROTATE_270],
    [Flip.HORIZONTAL, Rotation.ROTATE_90, Flip.HORIZONTAL],
]
def summary = []
cases.each { steps ->
    def builder = new TransformedServerBuilder(ImageServerProvider.buildServer(source.toString(), BufferedImage.class))
    steps.each { step ->
        if (step instanceof Rotation) builder.rotate(step)
        else builder.flip(step)
    }
    def server = builder.build()
    try {
        def entry = project.addImage(server.getBuilder())
        entry.setImageName(steps.collect { it.name() }.join(' then '))
        def data = new ImageData(server)
        def annotation = PathObjects.createAnnotationObject(ROIs.createRectangleROI(3, 5, 7, 9, ImagePlane.getDefaultPlane()))
        annotation.setName('Nested-transform rectangle')
        data.getHierarchy().addObject(annotation)
        entry.saveImageData(data)
        def image = server.readRegion(RegionRequest.createInstance(server.getPath(), 1, 0, 0, server.getWidth(), server.getHeight()))
        def bytes = new ByteArrayOutputStream()
        for (int y = 0; y < image.height; y++) {
            for (int x = 0; x < image.width; x++) {
                def rgb = image.getRGB(x, y)
                bytes.write(rgb >> 16)
                bytes.write(rgb >> 8)
                bytes.write(rgb)
            }
        }
        def rgbHash = HexFormat.of().formatHex(MessageDigest.getInstance('SHA-256').digest(bytes.toByteArray()))
        summary.add([id: entry.getID(), width: server.getWidth(), height: server.getHeight(),
            x_um: server.getPixelCalibration().getPixelWidthMicrons(), y_um: server.getPixelCalibration().getPixelHeightMicrons(),
            bounds: [3, 5, 7, 9], rgb_sha256: rgbHash])
    } finally {
        server.close()
    }
}
project.syncChanges()
Files.writeString(output.resolve('reference.json'), GsonTools.getInstance(true).toJson(summary) + '\n')
