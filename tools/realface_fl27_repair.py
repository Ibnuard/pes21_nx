"""Conservative, per-source repairs for local FL27 conversion retries."""
from pathlib import Path
import numpy as np
from realface_source_empty_part import enclosed_source_mesh


def xyz(mesh):
    return np.array([(v.position.x, v.position.y, v.position.z)
                     for v in mesh.vertices], dtype=float) * 100.


def faces(mesh):
    ix = {id(v): i for i, v in enumerate(mesh.vertices)}
    return np.array([[ix[id(v)] for v in f.vertices] for f in mesh.faces], dtype=int)


def repair_missing_positions(mesh):
    """Fill isolated missing positions only, using their own triangle one-ring."""
    pos = xyz(mesh)
    bad = np.flatnonzero(~np.isfinite(pos).all(axis=1))
    if not len(bad):
        return 0
    if len(bad) > 4 or len(pos) < 500 * len(bad) or not np.isnan(pos[bad]).all():
        raise ValueError('Not an isolated position defect')
    tri = faces(mesh)
    matrix = np.eye(len(bad))
    targets = np.zeros((len(bad), 3))
    for row, i in enumerate(bad):
        ring = np.setdiff1d(tri[(tri == i).any(axis=1)], [i])
        valid = pos[np.setdiff1d(ring, bad)]
        if len(valid) < 4 or np.linalg.norm(np.ptp(valid, axis=0)) > 1.5:
            raise ValueError('Missing vertex lacks a bounded local neighbourhood')
        matrix[row, np.isin(bad, ring)] = -1. / len(ring)
        targets[row] = valid.sum(axis=0) / len(ring)
    if np.linalg.cond(matrix) > 2.:
        raise ValueError('Ill-conditioned vertex neighbourhood')
    pos[bad] = np.linalg.solve(matrix, targets)
    incident = tri[np.isin(tri, bad).any(axis=1)]
    # An existing seam can already have two coincident finite endpoints.
    # The ordinary same-binding degenerate-face checks still apply to it.
    existing = xyz(mesh)[incident]
    repeated = (existing == np.roll(existing, 1, axis=1)).all(axis=2).any(axis=1)
    patch = pos[incident[~repeated]]
    normal = np.cross(patch[:, 1] - patch[:, 0], patch[:, 2] - patch[:, 0])
    if not len(patch) or np.linalg.norm(normal, axis=1).min() < 1e-6:
        raise ValueError('Degenerate position repair')
    for i in bad:
        v = mesh.vertices[i].position
        v.x, v.y, v.z = (pos[i] / 100.).tolist()
    return len(bad)


def remove_enclosed_helper(face, hair):
    """Prove that a textureless, scaled duplicate is inside its own skin."""
    skin, triangles = [], []
    for mesh in face.meshes:
        if mesh.materialInstance.technique == 'pes3DDF_Skin_Face':
            triangles.extend(faces(mesh) + len(skin))
            skin.extend(xyz(mesh))
    def base(m):
        tex = dict(m.materialInstance.textures).get('Base_Tex_SRGB')
        return tex.filename if tex else None
    def weights(m):
        return [{b.name: w for b, w in v.boneMapping.items() if w > 0} for v in m.vertices]

    pending = [m for m in hair.meshes if base(m) == '' and
               m.materialInstance.technique.startswith('pes3DDF_Hair') and
               all(not t.filename or (k, t.filename) == ('CubeMap_Tex_LIN', 'haircube_cbm.dds')
                   for k, t in m.materialInstance.textures)]
    if len(pending) != 1:
        raise ValueError('Unknown textureless material')
    helper = pending[0]
    pts = xyz(helper)
    twins = [m for m in hair.meshes if base(m) == 'hair_parts_bsm_alp.dds' and
             len(m.faces) == len(helper.faces) and len(m.vertices) == len(pts)
             and weights(m) == weights(helper)]
    if len(twins) != 1:
        raise ValueError('No matching visible original')
    orig = xyz(twins[0])
    if (np.ptp(pts, axis=0).max() > 4 or
            np.abs(pts - pts.mean(axis=0) - .2 * (orig - orig.mean(axis=0))).max() > .16):
        raise ValueError('Not a scaled helper')
    proof = enclosed_source_mesh(pts, skin, triangles, max_span=4.)
    if not proof or proof['source_skin_clearance_lower_bound_cm'] < 2:
        raise ValueError('Unproven enclosure')
    hair.meshes.remove(helper)
    return proof


def adapt(models):
    """Call only after source identity verification and before atlas baking."""
    face, hair = models['face'], models['hair']
    report = {}
    for m in face.meshes:
        mat = m.materialInstance
        t = dict(mat.textures).get('Base_Tex_SRGB')
        if not t or Path(t.filename).name.lower() != 'face_bsm_alp.dds':
            continue
        if mat.technique == 'pes3DDF_Skin_Face_LNM':
            mat.technique = 'pes3DDF_Skin_Face'
            report['face_diffuse_lnm'] = True
        if mat.technique == 'pes3DDF_Skin_Face':
            count = repair_missing_positions(m)
            if count:
                report['missing_positions'] = count
    if any(t.filename == '' and k == 'Base_Tex_SRGB'
           for m in hair.meshes for k, t in m.materialInstance.textures):
        report['buried_helper'] = remove_enclosed_helper(face, hair)
    return report
