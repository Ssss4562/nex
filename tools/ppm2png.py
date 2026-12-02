import sys
from PIL import Image
for f in sys.argv[1:]:
    Image.open(f).save(f.replace('.ppm','.png'))
