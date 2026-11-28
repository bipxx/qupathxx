// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import qupath.lib.images.ImageData
import qupath.lib.images.servers.ImageServerProvider
import qupath.lib.objects.PathObjects
import qupath.lib.projects.Projects
import qupath.lib.regions.ImagePlane
import qupath.lib.roi.ROIs

def target = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def project = Projects.createProject(Files.createDirectory(target.resolve('project')).toFile(), BufferedImage.class)
def server = ImageServerProvider.buildServer(source.toString(), BufferedImage.class)
try {
    println(server.getBuilder().class)
    println([server.nChannels(), server.nZSlices(), server.nTimepoints()])
    assert [server.nChannels(), server.nZSlices(), server.nTimepoints()] == [2, 3, 2]
    def entry = project.addImage(server.getBuilder())
    entry.setImageName('ImageJ hyperstack')
    def data = new ImageData(server)
    def roi = ROIs.createRectangleROI(1, 2, 4, 3, ImagePlane.getPlaneWithChannel(1, 2, 1))
    def obj = PathObjects.createAnnotationObject(roi)
    obj.setName('Plane-specific annotation')
    obj.getMeasurementList().put('Synthetic intensity', 43.125)
    data.getHierarchy().addObject(obj)
    println('Annotation UUID: ' + obj.getID())
    entry.saveImageData(data)
    project.syncChanges()
} finally {
    server.close()
}
