"""Material graph for the native Blitz Ocean shader nodes."""

import bpy


MATERIAL_NAME = "Blitz Ocean Surface"


def _node(tree, node_type, name, x, y):
    node = tree.nodes.new(node_type)
    node.name = name
    node.label = name
    node.location = (x, y)
    return node


def _input(node, name, value):
    socket = node.inputs.get(name)
    if socket is not None:
        socket.default_value = value


def _link(tree, output, node, input_name):
    tree.links.new(output, node.inputs[input_name])


def _set_driver(socket, scene, time_scale):
    driver = socket.driver_add("default_value").driver
    driver.type = 'SCRIPTED'
    variable = driver.variables.new()
    variable.name = "fps"
    variable.type = 'SINGLE_PROP'
    variable.targets[0].id_type = 'SCENE'
    variable.targets[0].id = scene
    variable.targets[0].data_path = "render.fps"
    driver.expression = f"frame / max(1.0, fps) * {time_scale:.8g}"


def _image_sequence(tree, name, path, frame_start, frame_end, x, y, non_color=True, frame_offset=0):
    if not path:
        return None
    first = path.format(frame=frame_start)
    image = bpy.data.images.load(first, check_existing=True)
    image.source = 'SEQUENCE'
    if non_color:
        image.colorspace_settings.name = 'Non-Color'
    node = _node(tree, 'ShaderNodeTexImage', name, x, y)
    node.image = image
    node.extension = 'REPEAT'
    node.image_user.frame_start = frame_start
    node.image_user.frame_duration = max(1, frame_end - frame_start + 1)
    node.image_user.frame_offset = frame_offset
    node.image_user.use_cyclic = True
    node.image_user.use_auto_refresh = True
    return node


def _remap_fft_vector(tree, source, x, y):
    separate = _node(tree, 'ShaderNodeSeparateXYZ', source.name + " Separate", x, y)
    _link(tree, source.outputs['Color'], separate, 'Vector')
    combine = _node(tree, 'ShaderNodeCombineXYZ', source.name + " Z-up", x + 180, y)
    _link(tree, separate.outputs['X'], combine, 'X')
    _link(tree, separate.outputs['Z'], combine, 'Y')
    _link(tree, separate.outputs['Y'], combine, 'Z')
    return combine.outputs['Vector']


def create_material(context, fft_paths=None):
    settings = context.scene.blitz_ocean
    material = bpy.data.materials.get(MATERIAL_NAME)
    if material is None:
        material = bpy.data.materials.new(MATERIAL_NAME)
        material.use_nodes = True
    tree = material.node_tree
    tree.nodes.clear()

    material.surface_render_method = 'DITHERED'
    material.displacement_method = 'DISPLACEMENT'
    material.use_transparent_shadow = False

    output = _node(tree, 'ShaderNodeOutputMaterial', "Ocean Output", 1400, 160)
    texcoord = _node(tree, 'ShaderNodeTexCoord', "Rest Position", -1600, 300)
    object_info = _node(tree, 'ShaderNodeObjectInfo', "Patch Origin", -1600, 80)

    rest_world = _node(tree, 'ShaderNodeVectorMath', "Rest World", -1370, 320)
    rest_world.operation = 'ADD'
    _link(tree, texcoord.outputs['Object'], rest_world, 0)
    _link(tree, object_info.outputs['Location'], rest_world, 1)

    coarse_attr = _node(tree, 'ShaderNodeAttribute', "Coarse Position", -1600, -180)
    coarse_attr.attribute_name = "ocean_coarse"
    coarse_world = _node(tree, 'ShaderNodeVectorMath', "Coarse World", -1370, -120)
    coarse_world.operation = 'ADD'
    _link(tree, coarse_attr.outputs['Vector'], coarse_world, 0)
    _link(tree, object_info.outputs['Location'], coarse_world, 1)

    morph_attr = _node(tree, 'ShaderNodeAttribute', "LOD Morph", -1370, -360)
    morph_attr.attribute_name = "ocean_morph"
    morph = _node(tree, 'ShaderNodeMix', "Geomorph", -1120, 250)
    morph.data_type = 'VECTOR'
    _link(tree, morph_attr.outputs['Fac'], morph, 'Factor')
    _link(tree, rest_world.outputs['Vector'], morph, 4)
    _link(tree, coarse_world.outputs['Vector'], morph, 5)

    waves = _node(tree, 'ShaderNodeOceanWaves', "Ocean Waves", -850, 350)
    _link(tree, morph.outputs[1], waves, 'Position')
    _input(waves, 'Time Delta', 1.0 / max(1, context.scene.render.fps))
    _input(waves, 'Amplitude', settings.amplitude)
    _input(waves, 'Wavelength', settings.wavelength)
    _input(waves, 'Speed', settings.speed)
    _input(waves, 'Steepness', settings.steepness)
    _input(waves, 'Direction', settings.wind_direction)
    _input(waves, 'Detail', settings.detail_strength)
    _input(waves, 'Fade Start', settings.geometric_fade_start)
    _input(waves, 'Fade End', settings.geometric_fade_end)
    _input(waves, 'Spectral Blend', 1.0 if settings.simulation_mode == 'FFT_BAKED' else 0.0)
    scene_time = _node(tree, 'GeometryNodeInputSceneTime', "Scene Time", -1120, 700)
    time_scale = _node(tree, 'ShaderNodeMath', "Ocean Time Scale", -880, 700)
    time_scale.operation = 'MULTIPLY'
    _link(tree, scene_time.outputs['Seconds'], time_scale, 0)
    time_scale.inputs[1].default_value = settings.time_scale
    _link(tree, time_scale.outputs[0], waves, 'Time')

    if fft_paths:
        scale = _node(tree, 'ShaderNodeVectorMath', "FFT UV Scale", -1370, -650)
        scale.operation = 'MULTIPLY'
        _link(tree, morph.outputs[1], scale, 0)
        scale.inputs[1].default_value = (1.0 / settings.fft_spatial_size,) * 3
        center = _node(tree, 'ShaderNodeVectorMath', "FFT UV Center", -1150, -650)
        center.operation = 'ADD'
        _link(tree, scale.outputs['Vector'], center, 0)
        center.inputs[1].default_value = (0.5, 0.5, 0.0)

        frame_start = fft_paths.get('frame_start', context.scene.frame_start)
        frame_end = fft_paths.get('frame_end', context.scene.frame_end)
        disp = _image_sequence(tree, "FFT Displacement", fft_paths.get('displacement'), frame_start, frame_end, -900, -500)
        disp_previous = _image_sequence(tree, "FFT Displacement Previous", fft_paths.get('displacement'), frame_start, frame_end, -900, -1200, frame_offset=-1)
        disp_next = _image_sequence(tree, "FFT Displacement Next", fft_paths.get('displacement'), frame_start, frame_end, -900, -1450, frame_offset=1)
        normal = _image_sequence(tree, "FFT Normals", fft_paths.get('normal'), frame_start, frame_end, -900, -750)
        foam = _image_sequence(tree, "FFT Foam", fft_paths.get('foam'), frame_start, frame_end, -900, -1000)
        for image_node in (disp, disp_previous, disp_next, normal, foam):
            if image_node:
                _link(tree, center.outputs['Vector'], image_node, 'Vector')
        if disp:
            _link(tree, _remap_fft_vector(tree, disp, -620, -500), waves, 'Spectral Displacement')
        if disp_previous:
            _link(tree, _remap_fft_vector(tree, disp_previous, -620, -1200), waves, 'Spectral Displacement Previous')
        if disp_next:
            _link(tree, _remap_fft_vector(tree, disp_next, -620, -1450), waves, 'Spectral Displacement Next')
        if normal:
            _link(tree, _remap_fft_vector(tree, normal, -620, -750), waves, 'Spectral Normal')
        if foam:
            _link(tree, foam.outputs['Color'], waves, 'Spectral Foam')

    _link(tree, waves.outputs['Displacement'], output, 'Displacement')

    surface = _node(tree, 'ShaderNodeOceanSurface', "Ocean Depth and Foam", -500, 0)
    _link(tree, waves.outputs['Normal'], surface, 'Normal')
    _link(tree, waves.outputs['Foam'], surface, 'Crest Foam')
    _link(tree, waves.outputs['Time'], surface, 'Time')
    _input(surface, 'Shallow Color', settings.shallow_color)
    _input(surface, 'Deep Color', settings.deep_color)
    _input(surface, 'Absorption', settings.absorption)
    _input(surface, 'Depth Scale', settings.depth_scale)
    _input(surface, 'Refraction', settings.refraction_strength)
    _input(surface, 'Shore Foam Depth', settings.foam_depth)
    _input(surface, 'Foam Coverage', settings.foam_coverage)
    _input(surface, 'Foam Decay', settings.foam_decay)
    emission = _node(tree, 'ShaderNodeEmission', "Water Body", 0, 180)
    _link(tree, surface.outputs['Color'], emission, 'Color')

    glossy = _node(tree, 'ShaderNodeBsdfAnisotropic', "Water Reflection", 0, 420)
    glossy.inputs['Color'].default_value = (1.0, 1.0, 1.0, 1.0)
    _input(glossy, 'Roughness', settings.roughness)
    _link(tree, waves.outputs['Normal'], glossy, 'Normal')

    fresnel = _node(tree, 'ShaderNodeFresnel', "Water Fresnel", -230, 550)
    _input(fresnel, 'IOR', settings.ior)
    _link(tree, waves.outputs['Normal'], fresnel, 'Normal')
    mix = _node(tree, 'ShaderNodeMixShader', "Reflection Fresnel", 300, 300)
    _link(tree, fresnel.outputs[0], mix, 0)
    _link(tree, emission.outputs[0], mix, 1)
    _link(tree, glossy.outputs[0], mix, 2)

    # Black transparency forces the forward transparent resource set while adding
    # no second radiance-behind contribution. Ocean Surface performs refraction.
    transparent = _node(tree, 'ShaderNodeBsdfTransparent', "Forward Ocean", 300, 20)
    transparent.inputs['Color'].default_value = (0.0, 0.0, 0.0, 1.0)
    add = _node(tree, 'ShaderNodeAddShader', "Ocean Closure", 650, 250)
    _link(tree, mix.outputs[0], add, 0)
    _link(tree, transparent.outputs[0], add, 1)

    if settings.debug_lods:
        debug = _node(tree, 'ShaderNodeEmission', "LOD Debug", 650, 520)
        _link(tree, object_info.outputs['Color'], debug, 'Color')
        _link(tree, debug.outputs[0], output, 'Surface')
    else:
        _link(tree, add.outputs[0], output, 'Surface')

    material.diffuse_color = settings.deep_color
    return material
