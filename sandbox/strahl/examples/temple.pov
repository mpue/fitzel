// temple.pov -- a POV-Ray scene to import: open it in the Strahl window, or
//     strahl temple.pov
//     strahl temple.pov -o temple.strahl
// It wants nothing from a POV-Ray installation; column.inc lies beside it.

#version 3.7;
#include "column.inc"

global_settings {
    assumed_gamma 1
    max_trace_level 8
    radiosity { count 100 }
}

camera {
    location <-1.9, 1.75, -10.4>
    look_at <0.25, 2.05, 0>
    right x*16/9
    angle 60
}

light_source { <-34, 30, -40>*10 rgb <1, 0.86, 0.66>*1.15 }

sky_sphere {
    pigment {
        gradient y
        color_map { [0 rgb <0.72, 0.76, 0.82>] [0.25 rgb <0.36, 0.52, 0.78>] [1 rgb <0.10, 0.22, 0.52>] }
    }
    pigment {
        bozo
        turbulence 0.65
        octaves 6
        omega 0.7
        color_map { [0 rgbt <1, 1, 1, 1>] [0.52 rgbt <1, 1, 1, 1>] [0.75 rgbt <0.95, 0.94, 0.92, 0.25>] [1 rgb 0.9] }
        scale <0.6, 0.18, 0.5>
    }
}

#declare T_Stone = texture {
    pigment { granite color_map { [0 rgb <0.62, 0.57, 0.48>] [0.5 rgb <0.72, 0.67, 0.58>] [1 rgb <0.80, 0.76, 0.68>] } scale 0.6 }
    normal { granite 0.12 scale 0.5 }
    finish { diffuse 0.75 }
}
#declare T_Floor = texture {
    checker
    texture { T_Column rotate y*35 }
    texture {
        pigment { agate color_map { [0 rgb <0.20, 0.25, 0.24>] [1 rgb <0.34, 0.40, 0.37>] } scale 0.4 }
        finish { diffuse 0.7 specular 0.4 roughness 0.01 reflection { 0.02, 0.35 } }
    }
}
#declare T_Bronze = texture {
    pigment { rgb <0.62, 0.40, 0.20> }
    normal { bumps 0.15 scale 0.08 }
    finish { diffuse 0.35 metallic specular 0.8 roughness 0.04 reflection { 0.28 metallic } }
}

// The ground and the steps up to the floor.
plane { y, -0.75 texture { pigment { bozo color_map { [0 rgb <0.30, 0.34, 0.16>] [1 rgb <0.46, 0.44, 0.24>] } scale 0.7 } normal { bumps 0.5 scale 0.1 } } }
#declare Step = 0;
#while (Step < 3)
    box { <-3.6 - Step*0.45, -0.25*(Step + 1), -5.0 - Step*0.45>, <3.6 + Step*0.45, -0.25*Step, 5.0 + Step*0.45> texture { T_Stone } }
    #declare Step = Step + 1;
#end
box { <-3.2, -0.01, -4.6>, <3.2, 0.005, 4.6> texture { T_Floor } }

// Two rows of columns, one of them broken.
#declare Col = object { Column(4.2, 0.36) }
#for (Row, -1, 1, 2)
    #for (i, 0, 4)
        #if (Row = 1 & i = 0)
            object { Shaft(1.7, 0.36, 20) texture { T_Column } translate <2.7, 0, -4> }
        #else
            object { Col translate <Row*2.7, 0, -4 + i*2> }
        #end
    #end
#end

// The beams over them, and the gable at the back.
box { <-3.15, 4.2, -2.4>, <-2.25, 4.75, 4.5> texture { T_Stone } }
box { <2.25, 4.2, -2.4>, <3.15, 4.75, 4.5> texture { T_Stone } }
prism {
    linear_sweep linear_spline 3.7, 4.5, 4, <-3.5, 0>, <3.5, 0>, <0, 1.35>, <-3.5, 0>
    rotate -90*x
    scale <1, 1, -1>
    translate y*4.75
    texture { T_Stone }
}

// On a pedestal a bowl of bronze, a ball of glass above it.
cylinder { 0, 0.9*y, 0.42 texture { T_Column scale 0.5 } }
lathe {
    cubic_spline 8, <0.1, -0.2>, <0.16, 0>, <0.12, 0.12>, <0.36, 0.30>, <0.62, 0.62>, <0.66, 0.70>, <0.60, 0.70>, <0.4, 0.6>
    texture { T_Bronze }
    translate 0.9*y
}
sphere {
    <0, 1.98, 0>, 0.42
    pigment { rgbf <0.92, 0.97, 1, 0.97> }
    finish { diffuse 0 specular 0.8 roughness 0.001 reflection { 0.04, 0.9 falloff 4 } }
    interior { ior 1.45 }
}
blob {
    threshold 0.5
    #declare S = seed(7);
    #declare i = 0;
    #while (i < 14)
        sphere { <rand(S) - 0.5, rand(S)*0.35, rand(S) - 0.5>*1.1, 0.35 + 0.15*rand(S), 1 }
        #declare i = i + 1;
    #end
    texture { T_Stone }
    translate <3.6, -0.15, -5.4>
}
