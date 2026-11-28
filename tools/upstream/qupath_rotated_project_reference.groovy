import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import qupath.lib.images.ImageData
import qupath.lib.images.servers.ImageServerProvider
import qupath.lib.images.servers.RotatedImageServer
import qupath.lib.images.servers.RotatedImageServer.Rotation
import qupath.lib.io.GsonTools
import qupath.lib.objects.PathObjects
import qupath.lib.projects.Projects
import qupath.lib.regions.ImagePlane
import qupath.lib.regions.RegionRequest
import qupath.lib.roi.ROIs

def output = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def project = Projects.createProject(Files.createDirectory(output.resolve('project')).toFile(), BufferedImage.class)
def summary = []
[Rotation.ROTATE_90, Rotation.ROTATE_180, Rotation.ROTATE_270].each { rotation ->
    def base = ImageServerProvider.buildServer(source.toString(), BufferedImage.class)
    def server = new RotatedImageServer(base, rotation)
    try {
        def entry = project.addImage(server.getBuilder())
        entry.setImageName(rotation.name())
        def data = new ImageData(server)
        def roi = ROIs.createRectangleROI(3, 5, 7, 9, ImagePlane.getDefaultPlane())
        def annotation = PathObjects.createAnnotationObject(roi)
        annotation.setName('Rotated-frame rectangle')
        data.getHierarchy().addObject(annotation)
        entry.saveImageData(data)
        def rgb = server.readRegion(RegionRequest.createInstance(server.getPath(), 1, 3, 5, 7, 9))
        def samples = (0..<rgb.height).collectMany { y ->
            (0..<rgb.width).collectMany { x ->
                def pixel = rgb.getRGB(x, y)
                [(pixel >> 16) & 255, (pixel >> 8) & 255, pixel & 255]
            }
        }
        summary.add([id: entry.getID(), rotation: rotation.name(), width: server.getWidth(),
            height: server.getHeight(), x_um: server.getPixelCalibration().getPixelWidthMicrons(),
            y_um: server.getPixelCalibration().getPixelHeightMicrons(), bounds: [3, 5, 7, 9], rgb: samples])
    } finally {
        server.close()
    }
}
project.syncChanges()
Files.writeString(output.resolve('reference.json'), GsonTools.getInstance(true).toJson(summary) + '\n')
