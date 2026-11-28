// SPDX-License-Identifier: AGPL-3.0-only
// Development-only producer for a synthetic ImageJ 1.54p TIFF.
import ij.IJ
import ij.io.FileSaver

def image = IJ.createHyperStack('Calibrated hyperstack', 9, 7, 2, 3, 2, 16)
def calibration = image.getCalibration()
calibration.pixelWidth = 0.25
calibration.pixelHeight = 0.5
calibration.pixelDepth = 1.5
calibration.frameInterval = 2.25
calibration.setUnit('um')
calibration.setTimeUnit('sec')
for (int page = 1; page <= image.getStackSize(); ++page) {
    def processor = image.getStack().getProcessor(page)
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 9; ++x)
            processor.set(x, y, 53 * ((page - 1) * 63 + y * 9 + x))
}
assert new FileSaver(image).saveAsTiffStack(args[0])
