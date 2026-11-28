// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import java.security.MessageDigest
import java.util.HexFormat
import qupath.lib.images.ImageData
import qupath.lib.images.servers.bioformats.BioFormatsServerBuilder
import qupath.lib.io.GsonTools
import qupath.lib.objects.PathObjects
import qupath.lib.projects.Projects
import qupath.lib.regions.ImagePlane
import qupath.lib.regions.RegionRequest
import qupath.lib.roi.ROIs

def target = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def label = args[2]
def server = new BioFormatsServerBuilder().buildServer(source.toUri())
if (server == null)
    throw new IllegalArgumentException("Bio-Formats could not open ${source}")
try {
    def project = Projects.createProject(Files.createDirectory(target.resolve('project')).toFile(), BufferedImage.class)
    def entry = project.addImage(server.getBuilder())
    entry.setImageName("${label} annotation review")
    def data = new ImageData(server)
    def roi = ROIs.createRectangleROI(3.25, 4.5, 7.125, 6.75, ImagePlane.getDefaultPlane())
    def annotation = PathObjects.createAnnotationObject(roi)
    annotation.setName("${label} review region")
    annotation.getMeasurementList().put('Reviewed area', roi.getArea())
    data.getHierarchy().addObject(annotation)
    entry.saveImageData(data)
    project.syncChanges()
    def image = server.readRegion(RegionRequest.createInstance(server.getPath(), 1, 0, 0, server.getWidth(), server.getHeight()))
    def bytes = new ByteArrayOutputStream()
    for (int y = 0; y < image.height; y++) {
        for (int x = 0; x < image.width; x++) {
            int rgb = image.getRGB(x, y)
            bytes.write(rgb >> 16)
            bytes.write(rgb >> 8)
            bytes.write(rgb)
        }
    }
    def reference = [entry: entry.getID(), width: server.getWidth(), height: server.getHeight(),
        rgb_sha256: HexFormat.of().formatHex(MessageDigest.getInstance('SHA-256').digest(bytes.toByteArray())),
        annotation_id: annotation.getID().toString(), name: annotation.getName(),
        bounds: [roi.getBoundsX(), roi.getBoundsY(), roi.getBoundsWidth(), roi.getBoundsHeight()],
        area: roi.getArea()]
    Files.writeString(target.resolve('reference.json'), GsonTools.getInstance(true).toJson(reference) + '\n')
} finally {
    server.close()
}
