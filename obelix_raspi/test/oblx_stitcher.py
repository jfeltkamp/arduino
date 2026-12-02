# Python 2/3 compatibility
from __future__ import print_function

import numpy as np
import cv2 as cv
import sys
import yaml
import os
modes = (cv.Stitcher_PANORAMA, cv.Stitcher_SCANS)

def main(img_lst):
    # read input images
    imgs = []
    for img_name in img_lst:
        img = cv.imread(cv.samples.findFile(img_name))
        if img is None:
            print("can't read image " + img_name)
            sys.exit(-1)
        imgs.append(img)


    cv.detail.BestOf2NearestMatcher()
    stitcher = cv.Stitcher.create(cv.Stitcher_SCANS)
    status, pano = stitcher.stitch(imgs)

    if status != cv.Stitcher_OK:
        print("Can't stitch images, error code = %d" % status)
        sys.exit(-1)

    cv.imwrite('result3.jpg', pano)
    print("stitching completed successfully. %s saved!")

    print('Done')


if __name__ == '__main__':
    build_info = cv.getBuildInformation()
    print("OpenCV build information:")
    print(build_info)

    folders = [x[0] for x in os.walk('gallery')]
    images = []
    for folder in folders:
        if os.path.exists(folder + '/index.yml'):
            img_yaml = yaml.safe_load(open(folder + '/index.yml'))
            images = [os.path.join(folder, os.path.basename(img['path'])) for img in img_yaml['images']]
            print(images)

    if images:
        main(images)
        cv.destroyAllWindows()