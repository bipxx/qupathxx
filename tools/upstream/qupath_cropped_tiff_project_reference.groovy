// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import java.security.MessageDigest
import java.util.HexFormat
import qupath.lib.images.ImageData
import qupath.lib.images.servers.CroppedImageServer
import qupath.lib.regions.ImageRegion
import qupath.lib.images.servers.bioformats.BioFormatsServerBuilder
import qupath.lib.io.GsonTools
import qupath.lib.objects.PathObjects
import qupath.lib.projects.Projects
import qupath.lib.regions.ImagePlane
import qupath.lib.regions.RegionRequest
import qupath.lib.roi.ROIs

def target = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def project = Projects.createProject(Files.createDirectory(target.resolve('project')).toFile(), BufferedImage.class)
def results = (0..1).collect { int series ->
    try (def original = new BioFormatsServerBuilder().buildServer(source.toUri(), '--series', series.toString())) {
        assert original.getSeries() == series
        def server = new CroppedImageServer(original, ImageRegion.createInstance(5 + series, 3, 19, 16, 0, 0))
        def entry = project.addImage(server.getBuilder())
        entry.setImageName('Scene ' + series)
        def data = new ImageData(server)
        def roi = ROIs.createRectangleROI(3.25 + series, 4.5, 7.125, 6.75, ImagePlane.getDefaultPlane())
        def annotation = PathObjects.createAnnotationObject(roi)
        annotation.setName('Review scene ' + series)
        annotation.getMeasurementList().put('Reviewed area', roi.getArea())
        data.getHierarchy().addObject(annotation)
        entry.saveImageData(data)
        def image = server.readRegion(RegionRequest.createInstance(server.getPath(), 1, 0, 0, server.getWidth(), server.getHeight()))
        def bytes = new ByteArrayOutputStream()
        for (int y = 0; y < image.height; y++) {
            for (int x = 0; x < image.width; x++) {
                int value = image.getRaster().getSample(x, y, 0)
                bytes.write(value)
                bytes.write(value >> 8)
            }
        }
        [entry: entry.getID(), origin: [5 + series, 3], series: series, width: server.getWidth(), height: server.getHeight(),
         pitch: [server.getPixelCalibration().getPixelWidthMicrons(), server.getPixelCalibration().getPixelHeightMicrons()],
         u16le_sha256: HexFormat.of().formatHex(MessageDigest.getInstance('SHA-256').digest(bytes.toByteArray())),
         annotation_id: annotation.getID().toString(), name: annotation.getName(),
         bounds: [roi.getBoundsX(), roi.getBoundsY(), roi.getBoundsWidth(), roi.getBoundsHeight()], area: roi.getArea()]
    }
}
project.syncChanges()
Files.writeString(target.resolve('reference.json'), GsonTools.getInstance(true).toJson(results) + '\n')
