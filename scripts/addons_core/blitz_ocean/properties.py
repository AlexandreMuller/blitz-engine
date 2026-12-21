import bpy
from bpy.props import BoolProperty, EnumProperty, FloatProperty, FloatVectorProperty, IntProperty, PointerProperty


class BLITZ_OCEAN_Settings(bpy.types.PropertyGroup):
    resolution: IntProperty(name="Resolução do patch", default=64, min=16, max=256)
    levels: IntProperty(name="Níveis de LOD", default=6, min=2, max=10)
    base_cell_size: FloatProperty(name="Célula inicial (m)", default=0.5, min=0.01, max=100.0)
    ocean_level: FloatProperty(name="Nível do mar (m)", default=0.0)
    max_wave_height: FloatProperty(name="Altura máxima", default=3.0, min=0.01, max=100.0)
    morph_start: FloatProperty(name="Início do morph", default=0.75, min=0.5, max=0.98)
    morph_end: FloatProperty(name="Fim do morph", default=0.95, min=0.52, max=1.0)
    horizon_distance: FloatProperty(name="Horizonte (m)", default=20000.0, min=100.0)

    time_scale: FloatProperty(name="Escala do tempo", default=1.0, min=0.0, max=20.0)
    amplitude: FloatProperty(name="Amplitude", default=0.65, min=0.0, max=20.0)
    wavelength: FloatProperty(name="Comprimento", default=18.0, min=0.1, max=1000.0)
    speed: FloatProperty(name="Velocidade", default=1.0, min=0.0, max=20.0)
    steepness: FloatProperty(name="Steepness", default=0.65, min=0.0, max=1.0)
    wind_direction: FloatProperty(name="Direção do vento", default=0.65, subtype='ANGLE')
    detail_strength: FloatProperty(name="Detalhe das normais", default=0.35, min=0.0, max=4.0)
    geometric_fade_start: FloatProperty(name="Fade geométrico", default=120.0, min=0.0)
    geometric_fade_end: FloatProperty(name="Fim do fade", default=700.0, min=1.0)

    shallow_color: FloatVectorProperty(name="Cor rasa", default=(0.035, 0.30, 0.34, 1.0), min=0.0, max=1.0, size=4, subtype='COLOR')
    deep_color: FloatVectorProperty(name="Cor profunda", default=(0.004, 0.035, 0.09, 1.0), min=0.0, max=1.0, size=4, subtype='COLOR')
    absorption: FloatVectorProperty(name="Absorção RGB", default=(0.35, 0.08, 0.04), min=0.0, max=10.0, size=3)
    depth_scale: FloatProperty(name="Escala de profundidade", default=0.20, min=0.0, max=10.0)
    roughness: FloatProperty(name="Rugosidade", default=0.08, min=0.005, max=1.0)
    ior: FloatProperty(name="IOR", default=1.333, min=1.0, max=2.5)
    refraction_strength: FloatProperty(name="Refração", default=0.12, min=0.0, max=1.0)
    foam_coverage: FloatProperty(name="Cobertura de espuma", default=0.65, min=0.0, max=1.0)
    foam_depth: FloatProperty(name="Profundidade da espuma", default=0.65, min=0.0, max=20.0)
    foam_decay: FloatProperty(name="Decaimento da espuma", default=0.92, min=0.0, max=1.0)

    simulation_mode: EnumProperty(
        name="Simulação",
        items=(
            ('GERSTNER', "Gerstner", "Ondas procedurais em tempo real"),
            ('FFT_BAKED', "FFT em cache", "Sequências geradas pelo modificador Ocean"),
        ),
        default='GERSTNER',
    )
    fft_source: PointerProperty(name="Fonte FFT", type=bpy.types.Object)
    fft_spatial_size: FloatProperty(name="Escala FFT", default=50.0, min=1.0)
    fft_resolution: IntProperty(
        name="Resolução FFT",
        description="O cache terá 2^N por 2^N texels por frame",
        default=8, min=5, max=12,
    )
    debug_lods: BoolProperty(name="Cores de debug dos LODs", default=False)


def register():
    bpy.types.Scene.blitz_ocean = PointerProperty(type=BLITZ_OCEAN_Settings)


def unregister():
    del bpy.types.Scene.blitz_ocean
