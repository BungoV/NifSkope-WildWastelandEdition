/***** BEGIN LICENSE BLOCK *****

BSD License

Copyright (c) 2005-2015, NIF File Format Library and Tools
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the NIF File Format Library and Tools project may not be
   used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

***** END LICENCE BLOCK *****/

#ifndef GLPARTICLES_H
#define GLPARTICLES_H

#include "gl/glnode.h" // Inherited

#include <QPersistentModelIndex>
#include <QVector>


//! @file glparticles.h Particles

class Particles : public Node
{
	friend class ParticleController;
	friend class PSysSimController;

public:
	Particles( Scene * s, const QModelIndex & b ) : Node( s, b ) {}

	void clear() override;
	void transform() override;

	void transformShapes() override;

	void drawShapes( NodeList * secondPass = nullptr ) override;

	BoundSphere bounds() const override;

	//! The live sprites as static world-space triangles, for baking to a mesh.
	/*! Builds exactly what particles.geom builds on the GPU — one screen-aligned
	 *  quad per live particle — with `viewAxis` standing in for the camera,
	 *  because static geometry cannot turn to face anyone.
	 *
	 *  Positions INTEGRATE frame to frame, so this is only meaningful once the
	 *  scene has been stepped to the wanted instant. Jumping the timeline there
	 *  and baking gives whatever the simulator last happened to hold. */
	bool bakeSprites( const Vector3 & viewAxis, QVector<Vector3> & tris,
	                  QVector<Vector2> & uvs, QVector<Color4> & cols );

	//! Live sprites right now, so a test can hold it against the file's cap.
	int liveCount() const { return active; }

	/*! lane FXCHECK1: run this system's simulation from `from` to `to` in `step` second steps, as if the
	 *  emitters had been burning before the shot (the game's are warm when you arrive). Returns the steps run
	 *  (0: no simulated controller). The next draw at `to` changes nothing (dt 0). */
	int wwPreroll( float from, float to, float step );

	//! The per-sprite atlas cell offsets, so a test can watch the flipbook run.
	const QVector<Vector2> & spriteCells() const { return uvOffsets; }

	//! The properties the sprites draw with, so a bake can reuse them.
	QModelIndex shaderProperty() const { return QModelIndex( iShaderProp ); }
	QModelIndex alphaProperty() const { return QModelIndex( iAlphaProp ); }

	const QVector<Vector3> & particleVerts() const { return verts; }
	const QVector<Color4> & particleColors() const { return colors; }
	const QVector<float> & particleSizes() const { return sizes; }
	const QVector<float> & particleAngles() const { return angles; }
	const QVector<Vector2> & particleUvOffsets() const { return uvOffsets; }
	Vector2 particleSpriteCell() { return spriteUVCell(); }
	float particleBaseSize() const { return size; }

protected:
	//! Flipbook cell size: the UV scale one sprite covers of an atlas sheet.
	/*! Shared by the draw path and the bake so the two cannot drift — the same
	 *  reason buildRibbon was lifted out of drawPreview. */
	Vector2 spriteUVCell();

	void setController( const NifModel * nif, const QModelIndex & controller ) override;
	void updateImpl( const NifModel * nif, const QModelIndex & index ) override;

	QPersistentModelIndex iData;
	QPersistentModelIndex iShaderProp;   //!< FO4 BSEffectShaderProperty (direct link)
	QPersistentModelIndex iAlphaProp;    //!< FO4 NiAlphaProperty (direct link)
	bool updateData = false;

	QVector<Vector3> verts;
	QVector<Color4> colors;
	QVector<float> sizes;
	QVector<Vector2> uvOffsets;          //!< per-particle flipbook cell offsets
	Vector2 uvCell = Vector2( 1.0f, 1.0f );	//!< flipbook cell size (UV scale)
	QVector<float> angles;               //!< per-particle sprite rotation (radians)

	int active = 0;
	float size = 0;
};


#endif
