# SPDX-License-Identifier: AGPL-3.0-only
# Original Gehenna Audio application artwork, Gergely Szalay, 2026.
# Visual reference: Soundcraft KA0348-02. No manufacturer CAD or photo textures.
# Run: blender -b --factory-startup --disable-autoexec --python render.py
# Optional arguments after --: --output /path/to/eq_saddle_black.png
import bpy, math, pathlib, sys, argparse
from mathutils import Vector
ROOT=pathlib.Path(__file__).resolve().parent
parser=argparse.ArgumentParser()
parser.add_argument('--output',type=pathlib.Path,default=ROOT/'eq_saddle_black.png')
parser.add_argument('--blend',type=pathlib.Path)
args=parser.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
bpy.ops.object.select_all(action='SELECT');bpy.ops.object.delete(use_global=False)
for c in list(bpy.data.collections):
    if c.name!='Collection' and c.users==0:bpy.data.collections.remove(c)
model=bpy.data.collections.new('Gehenna_Soundcraft_Saddle');bpy.context.scene.collection.children.link(model)
def to_model(o):
    for c in list(o.users_collection):c.objects.unlink(o)
    model.objects.link(o);return o
def material(name,color,rough=.3,metal=0):
    m=bpy.data.materials.new(name);m.use_nodes=True
    p=m.node_tree.nodes.get('Principled BSDF');p.inputs['Base Color'].default_value=(*color,1)
    p.inputs['Metallic'].default_value=metal;p.inputs['Roughness'].default_value=rough
    p.inputs['IOR'].default_value=1.47
    return m
top=material('Saddle / black dielectric polished mould skin',(.0045,.0055,.0065),.225)
side=material('Saddle / satin black sidewall',(.006,.007,.008),.31)
white=material('Saddle / flush white index',(.78,.79,.77),.32)
insert=material('Saddle / recessed pale insert',(.62,.64,.61),.42)
dark=material('Saddle / recessed mount channel',(.002,.003,.004),.5)
# Almost imperceptible mould variation: sheen should read before microtexture.
for m,low,high in [(top,.215,.255),(side,.30,.34)]:
    n=m.node_tree.nodes;l=m.node_tree.links;p=n.get('Principled BSDF')
    noise=n.new('ShaderNodeTexNoise');noise.inputs['Scale'].default_value=180;noise.inputs['Detail'].default_value=2
    ramp=n.new('ShaderNodeMapRange');ramp.inputs['From Min'].default_value=0;ramp.inputs['From Max'].default_value=1
    ramp.inputs['To Min'].default_value=low;ramp.inputs['To Max'].default_value=high
    l.new(noise.outputs['Fac'],ramp.inputs['Value']);l.new(ramp.outputs['Result'],p.inputs['Roughness'])

def ztop(y):
    z=.30+.465*(abs(y)/1.24)**2.35
    for rib in [-.86,-.49,.49,.86]:z+=.028*math.exp(-((y-rib)/.055)**2)
    return z
def halfwidth(z):return .9-.13*z
core=[(-1.12+i*2.24/224,ztop(-1.12+i*2.24/224)) for i in range(225)]
# Smooth broad crown: Hermite rise into an elliptical outer roll, no flat rail.
z0=ztop(1.12);slope=.465*2.35*(1.12/1.24)**1.35/1.24
positive=[]
for i in range(1,25):
    t=i/24;z=(2*t**3-3*t**2+1)*z0+(t**3-2*t**2+t)*.18*slope+(-2*t**3+3*t**2)*.82
    positive.append((1.12+.18*t,z))
for i in range(1,33):
    a=math.pi/2*(1-i/32);positive.append((1.30+.19*math.cos(a),.61+.21*math.sin(a)))
positive.extend([(1.51,.20),(1.50,.13),(1.47,.065),(1.42,.025)])
profile=[(-y,z) for y,z in reversed(positive)]+core+positive
N=len(profile);verts=[(sgn*halfwidth(z),y,z) for sgn in [-1,1] for y,z in profile]
faces=[]
for i in range(N):j=(i+1)%N;faces.append((i,j,N+j,N+i))
faces.extend([tuple(reversed(range(N))),tuple(range(N,2*N))])
mesh=bpy.data.meshes.new('Saddle deep-profile solid');mesh.from_pydata(verts,[],faces);mesh.update()
body=bpy.data.objects.new('Saddle body — concave long-axis profile',mesh);model.objects.link(body)
mesh.materials.append(top);mesh.materials.append(side)
for p in mesh.polygons:
    p.material_index=1 if len(p.vertices)>4 else 0;p.use_smooth=len(p.vertices)==4
bevel=body.modifiers.new('Rolled shoulder and skirt edges','BEVEL');bevel.width=.065;bevel.segments=6;bevel.limit_method='ANGLE';bevel.angle_limit=.40
body.modifiers.new('Planar wall normals','WEIGHTED_NORMAL')
# Fix outward winding without affecting the photo-derived silhouette.
import bmesh
bm=bmesh.new();bm.from_mesh(mesh);bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces));bm.to_mesh(mesh);bm.free()

def box(name,loc,size,mat,bevel=.02,owned=True):
    bpy.ops.mesh.primitive_cube_add(size=1,location=loc);o=bpy.context.object;o.name=name;o.dimensions=size
    bpy.ops.object.transform_apply(location=False,rotation=False,scale=True)
    if bevel:
        b=o.modifiers.new('Edge radius','BEVEL');b.width=bevel;b.segments=4
        o.modifiers.new('Face normals','WEIGHTED_NORMAL')
    o.data.materials.append(mat)
    if owned:to_model(o)
    return o
# Underside cavity is construction detail, hidden in the installed view.
cutter=box('Temporary underside cavity cutter',(0,0,-.01),(1.52,2.48,.32),dark,.065)
bpy.context.view_layer.objects.active=cutter
for modifier in list(cutter.modifiers):bpy.ops.object.modifier_apply(modifier=modifier.name)
bpy.context.view_layer.objects.active=body
mod=body.modifiers.new('Recessed underside cavity','BOOLEAN');mod.operation='DIFFERENCE';mod.object=cutter
while list(body.modifiers).index(mod)>0:bpy.ops.object.modifier_move_up(modifier=mod.name)
bpy.ops.object.modifier_apply(modifier=mod.name);bpy.data.objects.remove(cutter,do_unlink=True)
tray=box('Recessed underside insert',(0,0,.135),(1.43,2.35,.055),insert,.025)
box('Mounting channel recess',(0,0,.103),(.12,1.60,.018),dark,.012)
for x in [-.47,.47]:box('Insert channel rib',(x,0,.091),(.07,1.98,.045),insert,.008)
for y in [-.65,.65]:box('Insert cross rib',(0,y,.087),(1.18,.07,.045),insert,.008)

# A flush strip follows the trough, then wraps down both visible long walls.
iv=[];iff=[]
for y in [-.043,.043]:
    z=ztop(y)+.0035;w=halfwidth(z)
    iv.extend([(-w,y,z),(w,y,z)])
iff.append((0,1,3,2))
for sgn in [-1,1]:
    start=len(iv)
    for y in [-.043,.043]:
        for z in [.027,ztop(y)+.003]:iv.append((sgn*(halfwidth(z)+.003),y,z))
    iff.append((start,start+1,start+3,start+2))
im=bpy.data.meshes.new('Index wrapping across saddle and down sidewalls');im.from_pydata(iv,[],iff);im.materials.append(white)
index=bpy.data.objects.new('Single white registration index',im);model.objects.link(index)
sol=index.modifiers.new('Thin flush marking','SOLIDIFY');sol.thickness=.002

floor_mat=material('Neutral review stage',(.095,.105,.12),.74)
floor=box('Neutral stage',(0,0,-.08),(200,200,.10),floor_mat,.0,False)
def area(name,loc,power,size,target,color=(1,1,1),shape='DISK',size_y=None):
    bpy.ops.object.light_add(type='AREA',location=loc);o=bpy.context.object;o.name=name;o.data.energy=power;o.data.color=color;o.data.shape=shape;o.data.size=size
    if size_y is not None:o.data.size_y=size_y
    o.rotation_euler=(Vector(target)-o.location).to_track_quat('-Z','Y').to_euler();return o
area('Neutral long softbox',(-2.4,-3.8,5.5),600,4.5,(0,0,.4),shape='RECTANGLE',size_y=1.4)
area('Shoulder reflection strip',(3,1.8,4.0),330,3.4,(0,0,.35),shape='RECTANGLE',size_y=.65)
area('Low neutral fill',(-3,2,2.5),65,4,(0,0,.2))
scene=bpy.context.scene;scene.name='Neutral material review'
scene.world.use_nodes=True
bg=scene.world.node_tree.nodes.get('Background');bg.inputs['Color'].default_value=(.07,.08,.10,1);bg.inputs['Strength'].default_value=.22
scene.render.engine='CYCLES';scene.cycles.samples=96;scene.cycles.use_denoising=True
scene.view_settings.view_transform='AgX';scene.view_settings.exposure=0
scene.render.image_settings.file_format='PNG';scene.render.image_settings.color_mode='RGBA';scene.render.resolution_percentage=100
scene.render.resolution_x=1200;scene.render.resolution_y=900
bpy.ops.object.camera_add(location=(4.2,-5.5,5.0));camera=bpy.context.object;camera.name='Neutral three-quarter review'
camera.rotation_euler=(Vector((0,0,.35))-camera.location).to_track_quat('-Z','Y').to_euler();camera.data.type='ORTHO';camera.data.ortho_scale=4.65;scene.camera=camera

# Compact grouped-control derivative: broader contact top and shorter travel-axis body.
for obj in model.objects:
    obj.scale.x*=1.08
    obj.scale.y*=.86

# Approved near-frontal UI export. Full camera frame preserves index alignment.
floor.hide_render=True
scene.render.film_transparent=True
camera.location=(0,-4.2,27)
camera.rotation_euler=(Vector((0,0,.32))-camera.location).to_track_quat('-Z','Y').to_euler()
camera.data.ortho_scale=3.35
scene.render.resolution_x=320
scene.render.resolution_y=400
args.output.parent.mkdir(parents=True,exist_ok=True)
scene.render.filepath=str(args.output)
bpy.ops.render.render(write_still=True)


# Two independently rendered dielectric finishes; no raster tinting.
if args.blend:
    args.blend.parent.mkdir(parents=True,exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=str(args.blend))
top.node_tree.nodes.get('Principled BSDF').inputs['Base Color'].default_value=(.22,.008,.012,1)
side.node_tree.nodes.get('Principled BSDF').inputs['Base Color'].default_value=(.105,.003,.005,1)
scene.render.filepath=str(args.output.with_name('eq_saddle_red.png'))
bpy.ops.render.render(write_still=True)
