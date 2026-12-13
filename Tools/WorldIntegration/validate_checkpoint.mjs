import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
import { pathToFileURL } from 'node:url';

export function validateRecord(record, sources, regional = false) {
  assert.equal(record.schemaVersion, 'flying.world-authoring.v1');
  assert.equal(record.status, 'checkpoint');
  assert.equal(sources.schemaVersion, 'flying.world-sources.v1');
  assert.equal(record.packageId, sources.packageId);
  assert.match(record.manifestSha256, /^[a-f0-9]{64}$/);
  assert.equal(record.manifestSha256, sources.manifestSha256);
  const pilot = sources.detail;
  const assetRoot = record.assetRoot ?? '/Game/Flying/Regional';
  const contentRoot = 'unreal/Content/' + assetRoot.slice('/Game/'.length);
  if (record.assetRoot && pilot) {
    assert.equal(assetRoot, '/Game/Flying/RegionalPreview/' + (sources.location?.airportId ?? 'LKCTRE'));
    assert.equal(record.previewSelectionBound, true);
    assert.equal(record.registrySelectionBound, false);
  } else {
    assert.equal(assetRoot, '/Game/Flying/Regional');
    assert.equal(record.registrySelectionBound, true);
  }
  const spatial = pilot?.sceneCoverage?.cropRepresentation === 'instanced-volumetric';
  const distant = pilot?.distantCanopy;
  const buildings = pilot?.buildings?.renderedBuildings ? pilot.buildings : undefined;
  const buildingMesh = 'SM_LKCTRE_Buildings';
  const cropMeshes = regional
    ? sources.entries.filter(entry => ['pilot-maize', 'pilot-rapeseed', 'pilot-wheat', 'pilot-crop'].includes(entry.material))
      .map(entry => [entry.name, entry.material === 'pilot-crop' ? 2 : 3, 'Crop'])
    : spatial
    ? [['SM_LKCTRE_Maize', 3, 'Crop'], ['SM_LKCTRE_Rapeseed', 3, 'Crop'], ['SM_LKCTRE_Wheat', 3, 'Crop']]
    : [['SM_LKCTRE_CropRows', 2, 'Crop']];
  if (regional) {
    assert(pilot && sources.location, 'Missing the configured regional source bundle');
    assert.deepEqual(record.location, sources.location);
    assert.deepEqual(record.detail, pilot);
    const instances = new Set(['pilot-tree', 'pilot-grass', 'pilot-maize', 'pilot-rapeseed', 'pilot-wheat']);
    assert.equal(record.loadedMeshCount, sources.entries.filter(entry => !instances.has(entry.material)).length);
    assert.equal(record.vegetationInstanceCount, pilot.trees);
    assert.equal(record.grassInstanceCount, pilot.grassClumps);
    assert.deepEqual(record.cropInstanceCount ?? {}, pilot.sceneCoverage?.cropInstances ?? {});
    assert(sources.entries.some(entry => entry.name.startsWith('SM_Runway_') && entry.source === sources.location.runwaySource));
    const terrain = record.importedBounds.find(bound => bound.mesh.endsWith('.SM_Terrain_LKCTRE_Detail'));
    assert.equal(terrain.lodTriangles?.length, 3);
    assert(terrain.imageryUv?.samples > 0);
    if (pilot.landCover) {
      const pixels = (pilot.bounds5514[2] - pilot.bounds5514[0]) * (pilot.bounds5514[3] - pilot.bounds5514[1])
        / pilot.orthophotoSpacingM ** 2;
      assert.equal(Object.values(pilot.landCover.areaPixels).reduce((sum, count) => sum + count, 0), Math.round(pixels));
    }
  } else if (pilot) {
    assert.deepEqual(record.detail, pilot);
    assert.equal(pilot.terrainSpacingM, 2);
    assert.equal(pilot.orthophotoSpacingM, 0.5);
    assert.equal(pilot.bounds5514[2] - pilot.bounds5514[0], 1024);
    assert.equal(pilot.bounds5514[3] - pilot.bounds5514[1], 1024);
    const trial = pilot.vegetationTrial;
    const planted = Boolean(pilot.sceneCoverage?.cropSpecies);
    const earlyCanopy = distant?.transitionM?.grass?.[0] < trial?.distanceM?.grassFade?.[0];
    assert.equal(record.savedMeshCount, (trial ? 4 + cropMeshes.length : 4) + Number(Boolean(buildings)));
    assert.equal(record.loadedMeshCount, (trial && !spatial ? 3 : 2) + Number(Boolean(buildings)));
    if (trial) {
      if (pilot.appearance) {
        const appearanceRevision = buildings ? 9 : earlyCanopy ? 8 : distant ? 7 : spatial ? 6 : planted ? 5
          : pilot.sceneCoverage ? 4 : pilot.transport ? 3 : 2;
        assert.equal(trial.appearanceRevision, appearanceRevision);
        assert.equal(pilot.landCover.imageIndependent, true);
        assert.equal(pilot.landCover.buildings, Boolean(buildings));
        const counts = Object.values(pilot.landCover.areaPixels);
        assert.equal(counts.length, pilot.transport ? 8 : 7);
        if (pilot.transport) {
          assert.deepEqual(Object.keys(pilot.transport.surfacePixels).sort(), ['asphalt', 'dirt', 'gravel']);
          assert(Object.values(pilot.transport.surfacePixels).every(count => Number.isInteger(count) && count > 0));
        }
        assert(counts.every(count => Number.isInteger(count) && count > 0));
        assert.equal(counts.reduce((sum, count) => sum + count, 0), 2048 ** 2);
      }
      if (distant) {
        assert(spatial);
        assert.equal(distant.representation, 'density-and-relief-on-terrain');
        assert.equal(distant.sceneSpacingM, 0.5);
        assert.deepEqual(Object.keys(distant.transitionM).sort(), ['crop', 'grass']);
        for (const kind of ['grass', 'crop']) {
          const instance = trial.distanceM[kind + 'Fade'];
          const transition = distant.transitionM[kind];
          if (earlyCanopy) {
            const [start, fullyVisible] = transition;
            assert(transition.length === 2 && transition.every(Number.isFinite));
            assert(start >= 0 && start < instance[0] && instance[0] < fullyVisible && fullyVisible < instance[1]);
          } else {
            assert.deepEqual(transition, instance);
          }
        }
        assert.deepEqual(Object.keys(distant.vegetationPixels).sort(), ['crop', 'grass']);
        const {crop, grass} = distant.vegetationPixels;
        const area = pilot.landCover.areaPixels;
        assert(Number.isInteger(crop) && crop > 0 && crop <= area.field);
        assert(Number.isInteger(grass) && grass > 0 && grass <= area.meadow + area.verge);
        for (const texture of ['canopy-cover.png', 'canopy-normal.png']) {
          assert.match(pilot.appearance[`appearance/${texture}`]?.sha256 ?? '', /^[a-f0-9]{64}$/);
        }
      }
      if (pilot.sceneCoverage) {
        assert(pilot.transport);
        const scene = pilot.sceneCoverage;
        const countCoverage = (records, names) => {
          assert.deepEqual(Object.keys(records).sort(), names.sort());
          const counts = Object.values(records);
          assert(counts.every(count => Number.isInteger(count) && count > 0));
          return counts.reduce((total, count) => total + count, 0);
        };
        const parcels = ['north', 'west', 'east', 'southeast'];
        if (planted) {
          assert.deepEqual(Object.keys(scene.cropSpecies).sort(), [...parcels].sort());
          assert.deepEqual([...new Set(Object.values(scene.cropSpecies))].sort(), ['maize', 'rapeseed', 'wheat']);
          assert.equal(scene.cropSpeciesVerified, false);
          assert.equal(countCoverage(scene.fieldPlants, parcels), trial.cropClumps);
          if (spatial) {
            const totals = {};
            for (const [parcel, species] of Object.entries(scene.cropSpecies)) {
              totals[species] = (totals[species] ?? 0) + scene.fieldPlants[parcel];
            }
            assert.deepEqual(scene.cropInstances, totals);
            assert.deepEqual(record.cropInstanceCount, totals);
          }
        } else {
          assert.equal(countCoverage(scene.fieldRows, parcels), trial.cropRows);
        }
        assert.equal(countCoverage(scene.treeBelts, ['runway-west', 'north-road', 'west-edge', 'south-valley']), trial.rowTrees);
        const grass = countCoverage(scene.grassByQuadrant, ['NW', 'NE', 'SW', 'SE']);
        assert.equal(grass + trial.shoulderGrassClumps, pilot.grassClumps);
        assert(Number.isInteger(scene.terrainHeightTrees) && Number.isInteger(scene.nonForestHeightTrees));
        assert(scene.nonForestHeightTrees > 0 && scene.terrainHeightTrees >= scene.nonForestHeightTrees);
        assert.equal(scene.terrainHeightTrees + trial.rowTrees, pilot.trees);
      }
      assert(Number.isInteger(trial.rowTrees) && trial.rowTrees > 0);
      assert(Number.isInteger(trial.shoulderGrassClumps) && trial.shoulderGrassClumps > 0);
      const cropCount = planted ? trial.cropClumps : trial.cropRows;
      assert(Number.isInteger(cropCount) && cropCount > 0);
      for (const [name] of cropMeshes) {
        assert(sources.entries.some(entry => entry.name === name && entry.triangles > 0));
      }
      for (const point of [trial.views.ground.startCm, trial.views.ground.targetCm,
        trial.views.flyover.startCm, trial.views.flyover.endCm, trial.views.flyover.targetCm]) {
        assert(point.length === 3 && point.every(Number.isFinite));
      }
    }
    assert.equal(record.vegetationInstanceCount, pilot.trees);
    assert.equal(record.grassInstanceCount, pilot.grassClumps);
    assert(Number.isInteger(record.grassInstanceCount) && record.grassInstanceCount > 0);
    const terrain = record.importedBounds.find(bound => bound.mesh.endsWith('.SM_Terrain_LKCTRE_Detail'));
    assert.equal(terrain?.lodCount, 3, 'Expected three terrain LODs');
    assert.equal(terrain.lodTriangles?.length, 3, 'Missing terrain LOD triangle counts');
    const [near, mid, far] = terrain.lodTriangles;
    const sourceTerrain = sources.entries.find(entry => entry.name === 'SM_Terrain_LKCTRE_Detail');
    assert([near, mid, far].every(count => Number.isInteger(count) && count > 0));
    assert.equal(near, sourceTerrain.triangles, 'Near terrain lost source triangles');
    assert(mid <= near * 0.30 && far <= near * 0.10 && far < mid, 'Terrain LOD reduction is missing');
    for (const name of ['SM_Terrain_LKCTRE_Detail', 'SM_Runway_LKCTRE']) {
      const measurement = record.importedBounds.find(bound => bound.mesh.endsWith(`.${name}`));
      assert(measurement?.imageryUv?.samples > 0, `Missing Unreal UV0 evidence: ${name}`);
      if (pilot.appearance) assert.match(measurement.material, /^M_LKCTRE_TurfDetail_[0-9a-f]{12}$/);
      for (let i = 0; i < 2; i++) {
        assert(measurement.imageryUv.minimum[i] >= -0.001 && measurement.imageryUv.maximum[i] <= 1.001);
        assert(measurement.imageryUv.maximum[i] > measurement.imageryUv.minimum[i]);
      }
    }
  } else {
    assert.equal(record.savedMeshCount, 20);
    assert.equal(record.loadedMeshCount, 19);
  }
  assert(Number.isInteger(record.vegetationInstanceCount) && record.vegetationInstanceCount >= Number(!regional));
  assert(record.importedBounds.some(bound => bound.mesh.includes(pilot ? 'SM_LKCTRE_Tree' : 'SM_Regional_Canopy') && bound.lodCount === 3));
  assert.equal(sources.entries.length, record.savedMeshCount);
  assert.equal(record.importedBounds.length, record.savedMeshCount);
  assert.equal(new Set(sources.entries.map(entry => entry.name)).size, record.savedMeshCount);
  assert.equal(new Set(record.artifacts.map(entry => entry.path)).size, record.artifacts.length);
  const appearance = sources.detail?.appearance;
  assert.equal(record.artifacts.length, sources.entries.length + (appearance ? 14 : 6) + (distant ? 2 : 0)
    + (buildings ? 2 : 0));
  if (pilot) {
    const materialArtifacts = appearance
      ? ['T_LKCTRE_TurfColor', 'T_LKCTRE_TurfNormal', 'T_LKCTRE_TurfRoughness', 'T_LKCTRE_TurfMask', 'T_LKCTRE_LandCover']
      : ['M_LKCTRE_Foliage'];
    if (distant) materialArtifacts.push('T_LKCTRE_CanopyCover', 'T_LKCTRE_CanopyNormal');
    if (buildings) {
      assert.deepEqual(buildings.bounds5514, pilot.bounds5514);
      assert.equal(buildings.heightDatum, 'Bpv');
      assert(buildings.sourceRasterSpacingM > 0);
      const {inspireOutlines, pointOnly, recoveredFromZabaged, unresolvedPointOnly} = buildings.sourceCounts;
      assert.equal(recoveredFromZabaged + unresolvedPointOnly.length, pointOnly);
      assert(Number.isInteger(buildings.renderedBuildings) && buildings.renderedBuildings > 0);
      assert.equal(buildings.renderedBuildings + buildings.insufficientHeight + buildings.outsideVisibleGeometry.length,
        inspireOutlines + recoveredFromZabaged);
      for (const input of Object.values(buildings.inputs)) {
        assert.equal(input.license, 'CC BY 4.0');
        assert.match(input.sha256, /^[a-f0-9]{64}$/);
      }
      const atlas = buildings.artifacts['buildings/T_LKCTRE_Buildings.png'];
      assert.match(atlas, /^[a-f0-9]{64}$/);
      const buildingMaterial = `M_LKCTRE_Buildings_${atlas.slice(0, 12)}`;
      const mesh = record.importedBounds.find(bound => bound.mesh.endsWith('.' + buildingMesh));
      const geometry = sources.entries.find(entry => entry.name === buildingMesh);
      assert(geometry?.triangles > 0 && mesh?.lodCount >= 1);
      assert.equal(mesh.material, buildingMaterial);
      materialArtifacts.push('T_LKCTRE_Buildings', buildingMaterial);
    }
    if (appearance) {
      const landscape = record.importedBounds.find(bound => bound.mesh.endsWith('.SM_Terrain_LKCTRE_Detail'));
      const revision = landscape.material.split('_').at(-1);
      const runway = record.importedBounds.find(bound => bound.mesh.endsWith('.SM_Runway_LKCTRE'));
      assert.equal(runway.material, landscape.material);
      materialArtifacts.push(landscape.material);
      for (const [name, count, material] of [['SM_LKCTRE_Tree', 3, 'Foliage'], ['SM_LKCTRE_Grass', 3, 'Grass'],
        ...cropMeshes]) {
        const mesh = record.importedBounds.find(bound => bound.mesh.endsWith('.' + name));
        assert.equal(mesh?.material, `M_LKCTRE_${material}Detail_${revision}`);
        materialArtifacts.push(mesh.material);
        assert.equal(mesh?.lodTriangles?.length, count, 'Missing distance levels for ' + name);
        assert(mesh.lodTriangles.every((value, lod, levels) => Number.isInteger(value) && value > 0
          && (lod === 0 || value < levels[lod - 1])), 'No reduced geometry for ' + name);
      }
    }
    for (const file of ['T_LKCTRE_Foliage', ...materialArtifacts]) {
      assert(record.artifacts.some(entry => entry.path.endsWith(`/${file}.uasset`)));
    }
  }
  assert(record.artifacts.some(entry => entry.path.endsWith('/DA_RegionalWorld.uasset')));
  assert(record.artifacts.some(entry => entry.path.endsWith('/M_RegionalOrtofoto.uasset')));
  assert(record.artifacts.some(entry => entry.path.endsWith('/T_RegionalOrtofoto.uasset')));
  assert.equal(record.unselectedRejected, true);
  assert.equal(record.sharedSelectionBound, true);
  assert.equal(record.relocatedRootBound, true);
  assert(Number.isFinite(sources.terrainVertexQuantizationMaxM));
  assert(sources.terrainVertexQuantizationMaxM >= 0 && sources.terrainVertexQuantizationMaxM <= 0.001);
  assert.equal(sources.networkRequired, false);
  for (const entry of sources.entries) {
    assert(record.importedBounds.some(bound => bound.mesh === `${assetRoot}/${entry.name}.${entry.name}`));
    assert(record.artifacts.some(artifact => artifact.path === `${contentRoot}/${entry.name}.uasset`));
    assert.match(entry.sourceSha256, /^[a-f0-9]{64}$/);
    assert.match(entry.fbxSha256, /^[a-f0-9]{64}$/);
  }
  for (const measurement of record.importedBounds) {
    assert(Number.isFinite(measurement.boundsMaxErrorM));
    assert(measurement.boundsMaxErrorM >= 0 && measurement.boundsMaxErrorM <= 0.01);
  }
}

export function validateAudit(record, sources, audit) {
  assert.equal(audit.schemaVersion, 'flying.world-source-audit.v1');
  assert.equal(audit.status, 'pass');
  assert.equal(audit.packageId, record.packageId);
  assert.equal(audit.manifestSha256, record.manifestSha256);
  assert.equal(audit.networkRequired, false);
  assert(Number.isInteger(audit.checkedInstalledMembers) && audit.checkedInstalledMembers > 0);
  assert.match(audit.recipeSha256, /^[a-f0-9]{64}$/);
  assert.equal(audit.recipeSha256, record.recipeSha256);
  assert.equal(audit.textureSha256, sources.textureSha256);
  assert.equal(audit.imagerySha256, sources.imagerySha256);
  assert.equal(audit.entries.length, sources.entries.length);
  assert.equal(new Set(audit.entries.map(entry => entry.name)).size, sources.entries.length);
  for (const source of sources.entries) {
    const audited = audit.entries.find(entry => entry.name === source.name);
    assert(audited, `Source omitted from audit: ${source.name}`);
    assert.equal(audited.sourceSha256, source.sourceSha256);
    assert.equal(audited.fbxSha256, source.fbxSha256);
    assert.match(audited.convertedArraySha256, /^[a-f0-9]{64}$/);
  }
  const recipes = ['audit_sources.py', 'author_world.py', 'export_blender.py', 'prepare_layers.py', 'prepare_sources.py'];
  if (sources.detail) recipes.push('lkctre_detail.py');
  if (sources.detail?.appearance) recipes.push('lkctre_appearance.py', 'lkctre_land_cover.py', 'author_lkctre_appearance.py');
  if (sources.detail?.transport) recipes.push('lkctre_roads.py');
  if (sources.detail?.buildings) recipes.push('lkctre_buildings.py');
  if (sources.detail?.buildings?.appearanceRevision === 2) recipes.push('lkctre_building_appearance.py');
  if (sources.detail?.sceneCoverage?.cropRepresentation === 'instanced-volumetric') recipes.push('lkctre_crop_meshes.py');
  if (sources.location) {
    assert.deepEqual(record.location, sources.location);
    assert.deepEqual(audit.location, sources.location);
    recipes.push('region_profile.py');
  }
  assert.deepEqual(Object.keys(audit.recipes).sort(), recipes.sort());
}

export function validateCheckpoint(root = process.cwd(), pilot = false, regionalPaths) {
  const read = relative => JSON.parse(fs.readFileSync(path.resolve(root, relative), 'utf8').replace(/^\uFEFF/, ''));
  const digest = payload => crypto.createHash('sha256').update(payload).digest('hex');
  const reports = regionalPaths?.reports ?? (pilot ? '.forgemind-tmp/world-integration' : 'docs/validation/world-integration');
  const source = regionalPaths?.sources ?? (pilot ? '.forgemind-tmp/managed/world' : reports);
  const record = read(`${reports}/authoring.json`);
  const sources = read(`${source}/sources.json`);
  if (pilot) assert(sources.detail, 'The saved world was not authored with the LKCTRE detail inputs');
  validateRecord(record, sources, Boolean(regionalPaths));
  if (sources.location) {
    assert.equal(digest(fs.readFileSync(path.resolve(root, source, 'region-profile.json'))), sources.location.profileSha256);
  }
  if (sources.detail?.buildings) {
    const buildings = sources.detail.buildings;
    for (const [file, checksum] of Object.entries(buildings.artifacts)) {
      assert.equal(digest(fs.readFileSync(path.resolve(root, source, file))), checksum, `Modified building evidence: ${file}`);
    }
    const evidence = read(`${source}/buildings/building-evidence.json`);
    assert.equal(Object.keys(evidence.rendered).length, buildings.renderedBuildings);
    assert.equal(evidence.insufficientHeight.length, buildings.insufficientHeight);
    if (buildings.appearanceRevision === 2) {
      const parts = Object.values(evidence.rendered).flatMap(feature => feature.parts);
      for (const style of ['house', 'outbuilding', 'barn', 'hall', 'civic']) {
        if (!regionalPaths) assert(buildings.styles[style] > 0);
        assert.equal(parts.filter(part => part.style === style).length, buildings.styles[style] ?? 0);
      }
      for (const feature of ['windows', 'doors', 'gates', 'roofAccessories']) {
        if (!regionalPaths) assert(buildings.detailCounts[feature] > 0);
        assert.equal(parts.reduce((count, part) => count + (part.details[feature] ?? 0), 0),
          buildings.detailCounts[feature] ?? 0);
      }
    }
  }
  const auditPayload = fs.readFileSync(path.resolve(root, reports, 'source-audit.json'));
  assert.equal(digest(auditPayload.toString('utf8').replace(/\r\n/g, '\n')), record.sourceAuditSha256, 'Audit report changed after asset save');
  const audit = JSON.parse(auditPayload.toString('utf8'));
  validateAudit(record, sources, audit);
  for (const [name, checksum] of Object.entries(audit.recipes)) {
    assert.equal(digest(fs.readFileSync(path.join(root, 'Tools/WorldIntegration', name))), checksum,
      `Recipe changed after asset save: ${name}`);
  }
  const baseline = read('docs/validation/editor-baseline/acceptance.json');
  for (const artifact of [...record.artifacts, ...baseline.artifacts.filter(entry => /\.(uasset|umap)$/.test(entry.path))]) {
    const absolute = path.resolve(root, artifact.path);
    assert(absolute.startsWith(path.resolve(root) + path.sep), 'Escaped asset path');
    const payload = fs.readFileSync(absolute);
    assert(payload.length > 1024, `Empty package: ${artifact.path}`);
    assert.equal(payload.subarray(0, 4).toString('hex'), 'c1832a9e', `Invalid package: ${artifact.path}`);
    assert.equal(digest(payload), artifact.sha256, `Modified package: ${artifact.path}`);
  }
  console.log('PASS: saved terrain checkpoint integrity, shared binding proof, source/recipe audit, canonical baseline unchanged. Not runtime/Shipping acceptance.');
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
  const [, , option, reports, sources] = process.argv;
  if (option === '--regional') assert(reports && sources, 'Pass the authoring reports and prepared bundle directories');
  validateCheckpoint(process.cwd(), option === '--lkctre-pilot', option === '--regional' ? {reports, sources} : undefined);
}
