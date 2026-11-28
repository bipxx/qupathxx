// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import java.security.MessageDigest
import java.util.HexFormat
import qupath.lib.images.ImageData
import qupath.lib.images.servers.openslide.OpenslideServerBuilder
import qupath.lib.io.GsonTools
import qupath.lib.objects.PathObjects
import qupath.lib.projects.Projects
import qupath.lib.regions.ImagePlane
import qupath.lib.regions.RegionRequest
import qupath.lib.roi.ROIs

def target = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def project = Projects.createProject(Files.createDirectory(target.resolve('project')).toFile(), BufferedImage.class)
def results = []
[[], ['--no-crop']].each { options ->
    def server = new OpenslideServerBuilder().buildServer(source.toUri(), options as String[])
    if (server == null)
        throw new IllegalArgumentException("OpenSlide could not open ${source}")
    try {
        def entry = project.addImage(server.getBuilder())
        entry.setImageName(options.isEmpty() ? 'Aperio review' : 'Aperio full canvas')
        def data = new ImageData(server)
        def roi = ROIs.createRectangleROI(407.25, 697.5, 17.125, 16.75, ImagePlane.getDefaultPlane())
        def annotation = PathObjects.createAnnotationObject(roi)
        annotation.setName('Saved Aperio review region')
        annotation.getMeasurementList().put('Reviewed area', roi.getArea())
        data.getHierarchy().addObject(annotation)
        entry.saveImageData(data)
        def crop = [404, 694, 64, 48]
        def image = server.readRegion(RegionRequest.createInstance(server.getPath(), 1, *crop))
        def bytes = new ByteArrayOutputStream()
        for (int y = 0; y < image.height; y++) {
            for (int x = 0; x < image.width; x++) {
                int rgb = image.getRGB(x, y)
                bytes.write(rgb >> 16)
                bytes.write(rgb >> 8)
                bytes.write(rgb)
            }
        }
        results.add([entry: entry.getID(), crop: crop, width: server.getWidth(), height: server.getHeight(),
            pitch: [server.getPixelCalibration().getPixelWidthMicrons(), server.getPixelCalibration().getPixelHeightMicrons()],
            rgb_sha256: HexFormat.of().formatHex(MessageDigest.getInstance('SHA-256').digest(bytes.toByteArray())),
            annotation_id: annotation.getID().toString(), name: annotation.getName(),
            bounds: [roi.getBoundsX(), roi.getBoundsY(), roi.getBoundsWidth(), roi.getBoundsHeight()],
            area: roi.getArea()])
    } finally {
        server.close()
    }
}
project.syncChanges()
Files.writeString(target.resolve('reference.json'), GsonTools.getInstance(true).toJson(results) + '\n')
