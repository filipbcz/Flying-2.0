"""Centimeter-scale crop geometry for the LKCTRE field instances."""

import numpy as np

CROP_MESH_NAMES = {
    'maize': 'SM_LKCTRE_Maize',
    'rapeseed': 'SM_LKCTRE_Rapeseed',
    'wheat': 'SM_LKCTRE_Wheat',
}

# Opaque color swatches in the foliage atlas, separate from the legacy cutouts.
CROP_SWATCHES = {
    'maize_stem': (84, 112, 50),
    'maize_leaf': (69, 108, 48),
    'maize_leaf_light': (91, 128, 57),
    'rape_stem': (85, 111, 58),
    'rape_leaf': (76, 104, 60),
    'rape_leaf_light': (92, 123, 69),
    'rape_petal': (225, 190, 48),
    'rape_petal_light': (237, 208, 74),
    'rape_center': (169, 131, 35),
    'wheat_stem': (117, 139, 73),
    'wheat_leaf': (99, 123, 66),
    'wheat_leaf_light': (123, 143, 77),
    'wheat_spike': (150, 151, 87),
    'wheat_kernel': (179, 173, 101),
    'wheat_kernel_light': (194, 181, 111),
}


def swatch_origin(index):
    return 384 + index % 4 * 32, 384 + index // 4 * 32


class CropMesh:
    def __init__(self):
        self.vertices = []
        self.uv = []
        self.faces = []
        self.colors = {name: swatch_origin(index) for index, name in enumerate(CROP_SWATCHES)}

    def triangles(self, points, faces, color):
        x, y = self.colors[color]
        uv = [(u / 512, 1 - v / 512) for u, v in ((x+10, y+10), (x+22, y+10), (x+16, y+22))]
        for face in faces:
            start = len(self.vertices)
            self.vertices.extend(points[index] for index in face)
            self.uv.extend(uv)
            self.faces.append((start, start+1, start+2))

    def stem(self, base, tip, lower, upper, color, sides=5):
        axis = tip - base
        axis /= np.linalg.norm(axis)
        side = np.cross(axis, [0, 1, 0])
        side /= np.linalg.norm(side)
        angles = np.arange(sides) * (2 * np.pi / sides)
        ring = np.cos(angles)[:, None] * side + np.sin(angles)[:, None] * np.cross(axis, side)
        points = np.vstack((base + lower * ring, tip + upper * ring))
        end = [(index + 1) % sides for index in range(sides)]
        faces = [(a, b, b+sides) for a, b in enumerate(end)]
        faces.extend((a, b+sides, a+sides) for a, b in enumerate(end))
        faces.extend((0, k+1, k) for k in range(1, sides-1))
        faces.extend((sides, sides+k, sides+k+1) for k in range(1, sides-1))
        self.triangles(points, faces, color)

    def leaf(self, root, angle, reach, rise, width, color, ridge, broad=False):
        forward = np.array([np.cos(angle), np.sin(angle), 0.])
        side = np.array([-forward[1], forward[0], 0.])
        stations = (0., .24, .52, .78, 1.)
        profile = (.08, .73, 1.0, .66, .05) if broad else (.12, 1., .86, .51, .025)
        points = []
        for t, half_width in zip(stations, profile):
            curve = rise*t + reach*.48*np.sin(np.pi*t)
            center = root + forward * reach*t + side * reach*.10*t*t + [0, 0, curve]
            margin = width*half_width
            points.extend((center-side*margin-[0, 0, .25*margin], center, center+side*margin-[0, 0, .38*margin]))
        for a in range(0, 12, 3):
            self.triangles(points, ((a, a+3, a+1), (a+1, a+3, a+4)), color)
            self.triangles(points, ((a+1, a+4, a+2), (a+2, a+4, a+5)), ridge)

    def result(self):
        return (np.asarray(self.vertices, dtype='float32'), np.asarray(self.uv, dtype='float32'),
                np.asarray(self.faces, dtype='int32'))


def maize():
    plant = CropMesh()
    rng = np.random.default_rng(265)
    roots = np.array([[0, 0, -1.5], [2, -3, 43], [7, -2, 77]], dtype='float64')
    plant.stem(roots[0], roots[1], 1.65, 1.2, 'maize_stem')
    plant.stem(roots[1], roots[2], 1.2, .53, 'maize_stem')
    for level, height in enumerate((13, 23, 36, 45, 54, 64, 71)):
        base = np.array([np.interp(height, roots[:, 2], roots[:, j]) for j in range(3)])
        angle = level * 2.67 + rng.uniform(-.27, .27)
        plant.leaf(base, angle, rng.uniform(23, 38), (level-2.3)*2.65+rng.uniform(-7, 4),
                   rng.uniform(2.8, 4.9), 'maize_leaf', 'maize_leaf_light')
    return plant.result()


def rapeseed():
    plant = CropMesh()
    rng = np.random.default_rng(729)
    for i, (x, y) in enumerate(((-20, -12), (21, -19), (7, 20), (-16, 15))):
        base = np.array([x, y, -1.5])
        head = base + [x*.43, y*.43, rng.uniform(59, 76)]
        plant.stem(base, head, .75, .28, 'rape_stem', sides=4)
        for j, t in enumerate((.17, .31, .48)):
            plant.leaf(base + (head-base)*t, i*1.3+j*2.35, rng.uniform(12, 21), rng.uniform(-1, 4),
                       rng.uniform(3.2, 5.2), 'rape_leaf', 'rape_leaf_light', broad=True)
        for j in range(3):
            angle = i*1.13 + j*2.12
            axis = np.array([np.cos(angle), np.sin(angle), 0.])
            end = head + axis * rng.uniform(8, 16) + [0, 0, rng.uniform(-5, 6)]
            plant.stem(head - [0, 0, 16+j*3], end, .30, .11, 'rape_stem', sides=3)
            for k in range(4):
                turn = angle + k*2.4
                flower = end + [4.1*np.cos(turn), 4.1*np.sin(turn), rng.uniform(-1.5, 3.4)]
                plant.stem(end, flower, .14, .08, 'rape_stem', sides=3)
                bloom(plant, flower, turn, rng.uniform(1.05, 1.63))
    return plant.result()


def bloom(plant, center, angle, size):
    for petal in range(4):
        a = angle + petal*np.pi/2
        axis = np.array([np.cos(a), np.sin(a), .24])
        side = np.array([-axis[1], axis[0], 0.])
        points = (center, center+size*(.78*axis+.59*side),
                  center+size*1.32*axis+[0, 0, .31], center+size*(.78*axis-.61*side))
        color = 'rape_petal_light' if petal % 2 else 'rape_petal'
        plant.triangles(points, ((0, 2, 1), (0, 3, 2)), color)
    plant.triangles((center+[-.39, -.22, .09], center+[.39, -.22, .09], center+[0, .44, .48]),
                    ((0, 1, 2),), 'rape_center')


def wheat():
    plant = CropMesh()
    rng = np.random.default_rng(385)
    for i in range(9):
        angle = i * 2.39996
        direction = np.array([np.cos(angle), np.sin(angle), 0.])
        base = direction * (8.5*np.sqrt(i)) - [0, 0, 1.5]
        spike = base + rng.uniform(2, 7)*direction + [0, 0, rng.uniform(47, 68)]
        plant.stem(base, spike, .38, .21, 'wheat_stem', sides=3)
        for j, t in enumerate((.29, .57)):
            plant.leaf(base + (spike-base)*t, angle+j*2.1, rng.uniform(11, 19), rng.uniform(0, 4),
                       rng.uniform(.72, 1.22), 'wheat_leaf', 'wheat_leaf_light')
        length = rng.uniform(7.5, 11)
        top = spike + 2.0*direction + [0, 0, length]
        plant.stem(spike, top, .75, .31, 'wheat_spike', sides=5)
        for k in range(6):
            a = angle + k*2.4
            outward = np.array([np.cos(a), np.sin(a), 0.])
            root = spike + (top-spike) * (.08 + .129*k)
            ear = root + outward*1.19 + [0, 0, 1.0]
            side = np.cross([0, 0, 1], outward) * .68
            points = (root, ear+side, ear+outward*.41, ear-side, ear+[0, 0, 1.6])
            plant.triangles(points, ((0, 1, 2), (0, 2, 3), (2, 1, 4), (3, 2, 4)),
                            'wheat_kernel_light' if k % 2 else 'wheat_kernel')
        plant.stem(top, top + .7*direction + [0, 0, 2.8], .25, .075, 'wheat_kernel_light', sides=3)
    return plant.result()


CROP_MODELS = dict(maize=maize, rapeseed=rapeseed, wheat=wheat)
