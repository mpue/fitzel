// column.inc -- a fluted column, for temple.pov. Included by it, and an
// example of an include file that can be imported on its own: what it
// declares becomes a Strahl library (import "column").

#ifndef (Column_Inc)
#declare Column_Inc = 1;

#declare T_Column = texture {
    pigment {
        marble
        turbulence 0.9
        color_map {
            [0.0 rgb <0.92, 0.90, 0.85>]
            [0.7 rgb <0.88, 0.85, 0.79>]
            [0.9 rgb <0.66, 0.62, 0.58>]
            [1.0 rgb <0.50, 0.47, 0.45>]
        }
        scale 0.8
        rotate <0, 20, 35>
    }
    finish { diffuse 0.8 specular 0.15 roughness 0.02 }
}

// The shaft of a column: H high, R thick at the foot, with N flutes cut into it.
#macro Shaft(H, R, N)
    difference {
        cone { 0, R, H*y, R*0.84 }
        #local i = 0;
        #while (i < N)
            cone {
                <R*1.06, 0.25, 0>, R*0.16, <R*0.90, H - 0.2, 0>, R*0.13
                rotate y*i*360/N
            }
            #local i = i + 1;
        #end
    }
#end

#macro Column(H, R)
    union {
        box { <-R*1.5, 0, -R*1.5>, <R*1.5, 0.14, R*1.5> }                 // plinth
        torus { R*1.08, R*0.2 scale <1, 0.8, 1> translate y*(0.14 + R*0.16) }
        object { Shaft(H - 0.75, R, 20) translate y*0.25 }
        lathe {                                                           // capital
            cubic_spline 6,
            <0, -0.1>, <R*0.80, 0>, <R*0.86, 0.1>, <R*1.15, 0.24>, <R*1.35, 0.28>, <R*1.6, 0.3>
            translate y*(H - 0.55)
        }
        box { <-R*1.5, H - 0.28, -R*1.5>, <R*1.5, H, R*1.5> }              // abacus
        texture { T_Column }
    }
#end

#end
