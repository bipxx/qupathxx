// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import qupath.lib.geom.Point2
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
def cls = PathClass.fromString('Review tile')
cls.setColor(0x27648e)
project.setPathClasses([cls])
def server = ImageServerProvider.buildServer(source.toString(), BufferedImage.class)
try {
    def entry = project.addImage(server.getBuilder())
    entry.setImageName('Saved tile detections')
    def data = new ImageData(server)
    def plane = ImagePlane.getDefaultPlane()
    def parent = PathObjects.createAnnotationObject(ROIs.createRectangleROI(1, 1, 27, 21, plane))
    parent.setName('Review area')
    def rois = [ROIs.createRectangleROI(3, 4, 6, 5, plane),
        ROIs.createPolygonROI([new Point2(13, 6), new Point2(20, 7), new Point2(15, 13)], plane)]
    def rows = []
    rois.eachWithIndex { roi, i ->
        def tile = PathObjects.createTileObject(roi, cls, null)
        tile.setName(i ? 'Irregular tile' : 'Rectangle tile')
        tile.getMetadata().put('Review', 'synthetic')
        tile.getMeasurementList().put('Synthetic intensity', 80.125 + i)
        parent.addChildObject(tile)
        rows.add([id: tile.getID().toString(), name: tile.getName(),
            parent: parent.getID().toString(), kind: tile.getClass().getSimpleName(),
            bounds: [roi.getBoundsX(), roi.getBoundsY(), roi.getBoundsWidth(), roi.getBoundsHeight()],
            area: roi.getArea(), classification: tile.getPathClass().toString(),
            value: tile.getMeasurementList().get('Synthetic intensity')])
    }
    data.getHierarchy().getRootObject().addChildObject(parent)
    entry.saveImageData(data)
    project.syncChanges()
    Files.writeString(target.resolve('reference.json'), GsonTools.getInstance(true).toJson(rows) + '\n')
} finally {
    server.close()
}
