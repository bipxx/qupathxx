// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import qupath.lib.images.ImageData
import qupath.lib.images.servers.ImageServerProvider
import qupath.lib.io.GsonTools
import qupath.lib.objects.PathObjects
import qupath.lib.objects.classes.PathClass
import qupath.lib.projects.Projects
import qupath.lib.regions.ImagePlane
import qupath.lib.roi.ROIs

def target = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def project = Projects.createProject(Files.createDirectory(target.resolve('project')).toFile(), BufferedImage.class)
def lineClass = PathClass.fromString('Length review')
def server = ImageServerProvider.buildServer(source.toString(), BufferedImage.class)
try {
    def entry = project.addImage(server.getBuilder())
    entry.setImageName('Saved line annotations')
    def data = new ImageData(server)
    def root = data.getHierarchy().getRootObject()
    def trackedPlane = ImagePlane.getPlaneWithChannel(0, 1, 2)
    def parent = PathObjects.createAnnotationObject(ROIs.createRectangleROI(1, 1, 17, 13, trackedPlane))
    parent.setName('Length review area')
    root.addChildObject(parent)
    def cases = [
        [parent: root, plane: ImagePlane.getDefaultPlane(), endpoints: [3.25d, 4.5d, 14.125d, 11.75d]],
        [parent: parent, plane: trackedPlane, endpoints: [12.875000000001d, 7.125d, 2.75d, 7.125d]],
    ]
    def calibration = server.getPixelCalibration()
    double sx = calibration.getPixelWidthMicrons()
    double sy = calibration.getPixelHeightMicrons()
    def rows = []
    cases.eachWithIndex { row, index ->
        def (x1, y1, x2, y2) = row.endpoints
        def roi = ROIs.createLineROI(x1, y1, x2, y2, row.plane)
        def line = PathObjects.createAnnotationObject(roi, lineClass)
        line.setName(index == 0 ? 'Diagonal span' : 'Reverse horizontal span')
        line.getMetadata().put('Review', 'synthetic length')
        line.getMeasurementList().put('Saved length um', roi.getScaledLength(sx, sy))
        row.parent.addChildObject(line)
        rows.add([id: line.getID().toString(), parent: index ? parent.getID().toString() : null,
            name: line.getName(), points: roi.getAllPoints().collect { [it.getX(), it.getY()] },
            plane: [roi.getC(), roi.getZ(), roi.getT()], classification: line.getPathClass().toString(),
            length_um: line.getMeasurementList().get('Saved length um')])
    }
    entry.saveImageData(data)
    project.syncChanges()
    Files.writeString(target.resolve('reference.json'), GsonTools.getInstance(true).toJson([pitch: [sx, sy], lines: rows]) + '\n')
} finally {
    server.close()
}
