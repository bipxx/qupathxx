// SPDX-License-Identifier: AGPL-3.0-only
import java.awt.image.BufferedImage
import java.nio.file.Files
import java.nio.file.Path
import qupath.imagej.detect.cells.WatershedCellDetection
import qupath.lib.images.ImageData
import qupath.lib.images.servers.ImageServerProvider
import qupath.lib.io.GsonTools
import qupath.lib.plugins.workflow.DefaultScriptableWorkflowStep
import qupath.lib.plugins.workflow.SimplePluginWorkflowStep
import qupath.lib.projects.Projects

def target = Path.of(args[0])
def source = Path.of(args[1]).toAbsolutePath()
def project = Projects.createProject(Files.createDirectory(target.resolve('project')).toFile(), BufferedImage.class)
def parameters = [enabled: true, count: 9007199254740993L, scales: [0.25d, 1.5d]]
def script = '// Recorded measurement µm\nsetImageType(\'BRIGHTFIELD_H_E\')\n'
def pluginArgs = '{"threshold":0.125,"cellExpansionMicrons":4.0}'
def before = '// Preparation\n'
def supported = [new DefaultScriptableWorkflowStep('Prepare', parameters, script),
    new SimplePluginWorkflowStep('Detect cells', WatershedCellDetection.class, pluginArgs, before, null)]
def cases = [
    [name: 'Complete workflow', steps: supported],
    [name: 'Unsupported parameter map', steps: supported + new DefaultScriptableWorkflowStep('Unsupported', [(1): 'integer key'], '')]
]
cases.each { item ->
    def server = ImageServerProvider.buildServer(source.toString(), BufferedImage.class)
    try {
        def entry = project.addImage(server.getBuilder())
        entry.setImageName(item.name)
        def data = new ImageData(server)
        data.setProperty('case', 'workflow fixture')
        item.steps.each { data.getHistoryWorkflow().addStep(it) }
        entry.saveImageData(data)
    } finally {
        server.close()
    }
}
project.syncChanges()
def reference = [[kind: 'script', name: supported[0].getName(), parameters: supported[0].getParameterMap(), script: supported[0].getScript()],
    [kind: 'plugin', name: supported[1].getName(), plugin_class: supported[1].getPluginClass(),
      arguments: pluginArgs, script_before: before, script_after: null]]
Files.writeString(target.resolve('reference.json'), GsonTools.getInstance(true).toJson(reference) + '\n')
