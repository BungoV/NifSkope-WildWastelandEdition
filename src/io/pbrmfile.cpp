#include "io/pbrmfile.h"

#include <QFile>
#include <cmath>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>


//! 64 MiB, per the spec.
static constexpr qint64 PBRM_MAX_PAYLOAD = 64 * 1024 * 1024;

//! Capabilities this build provides, as semantic name -> version. A requirement
//! naming anything else, or a higher version, fails closed.
static bool pbrmProvides( const QString & name, int version )
{
	if ( name == QLatin1String( "standard.primaryUv" ) )
		return version <= 1;
	if ( name == QLatin1String( "standard.thinWalled" ) )	// lane IMPOSTORSSS3: v1, the root thinWalled (not renamed in v7)
		return version <= 1;
	if ( name == QLatin1String( "standard.openPbrNames" ) )	// PBRM v7: every key below is read under its OpenPBR name (keymap7/map.tsv)
		return version <= 1;
	if ( name == QLatin1String( "standard.openPbrInputs" ) )	// PBRM v7: packed inputs/textures array
		return version <= 1;
	return false;
}


bool pbrmNormalisePath( const QString & authored, QString & out )
{
	out.clear();
	QString p = authored.trimmed();
	if ( p.isEmpty() )
		return false;			// "no texture", not an error

	p.replace( QLatin1Char( '/' ), QLatin1Char( '\\' ) );

	// Reject before collapsing, so a rejected shape cannot be normalised into an
	// accepted one: drive-qualified (C:\), UNC (\\host), root-qualified (\x) and
	// any parent traversal.
	if ( p.size() >= 2 && p.at( 1 ) == QLatin1Char( ':' ) )
		return false;
	if ( p.startsWith( QLatin1String( "\\\\" ) ) )
		return false;
	if ( p.startsWith( QLatin1Char( '\\' ) ) )
		return false;
	for ( const QString & seg : p.split( QLatin1Char( '\\' ) ) ) {
		if ( seg == QLatin1String( ".." ) )
			return false;
	}

	while ( p.startsWith( QLatin1String( ".\\" ) ) )
		p.remove( 0, 2 );
	while ( p.contains( QLatin1String( "\\\\" ) ) )
		p.replace( QLatin1String( "\\\\" ), QLatin1String( "\\" ) );

	p = p.toLower();

	// A leading "textures\" is optional so both authoring conventions resolve to
	// the same key.
	if ( p.startsWith( QLatin1String( "textures\\" ) ) )
		p.remove( 0, 9 );

	if ( p.isEmpty() )
		return false;

	out = p;
	return true;
}


static float pbrmNumber( const QJsonObject & values, const char * key, float dflt )
{
	const QJsonValue v = values.value( QLatin1String( key ) );
	return v.isDouble() ? float( v.toDouble() ) : dflt;
}

static bool pbrmBool( const QJsonObject & values, const char * key, bool dflt )
{
	const QJsonValue v = values.value( QLatin1String( key ) );
	return v.isBool() ? v.toBool() : dflt;
}

//! "#rrggbb" -> linear-ish float triple (kept as authored sRGB values).
static void pbrmColor( const QJsonObject & values, const char * key, float * rgb )
{
	const QJsonValue v = values.value( QLatin1String( key ) );
	if ( v.isArray() ) {
		const QJsonArray a = v.toArray();
		if ( a.size() >= 3 && a.at( 0 ).isDouble() && a.at( 1 ).isDouble() && a.at( 2 ).isDouble() ) {
			rgb[0] = qBound( 0.0f, float( a.at( 0 ).toDouble() ), 1.0f );
			rgb[1] = qBound( 0.0f, float( a.at( 1 ).toDouble() ), 1.0f );
			rgb[2] = qBound( 0.0f, float( a.at( 2 ).toDouble() ), 1.0f );
		}
		return;
	}
	if ( !v.isString() )
		return;
	QString s = v.toString().trimmed();
	if ( s.startsWith( QLatin1Char( '#' ) ) )
		s.remove( 0, 1 );
	if ( s.size() < 6 )
		return;
	bool okR = false, okG = false, okB = false;
	int r = s.mid( 0, 2 ).toInt( &okR, 16 );
	int g = s.mid( 2, 2 ).toInt( &okG, 16 );
	int b = s.mid( 4, 2 ).toInt( &okB, 16 );
	if ( okR && okG && okB ) {
		rgb[0] = float( r ) / 255.0f;
		rgb[1] = float( g ) / 255.0f;
		rgb[2] = float( b ) / 255.0f;
	}
}

//! Resolve one texture slot: enabled + a valid path is what makes it samplable.
static PbrmMaterial::Slot pbrmSlot( const QJsonObject & uv, const char * socket,
                                    QJsonObject & valuesOut, QStringList & diags )
{
	PbrmMaterial::Slot slot;
	valuesOut = QJsonObject();

	const QJsonValue sv = uv.value( QLatin1String( socket ) );
	if ( !sv.isObject() )
		return slot;
	const QJsonObject so = sv.toObject();

	slot.enabled = so.value( QStringLiteral( "enabled" ) ).toBool( false );
	slot.path = so.value( QStringLiteral( "path" ) ).toString();
	valuesOut = so.value( QStringLiteral( "values" ) ).toObject();

	if ( !slot.path.trimmed().isEmpty() ) {
		slot.pathValid = pbrmNormalisePath( slot.path, slot.lookupPath );
		if ( !slot.pathValid ) {
			// Per the spec this disables the slot and reports a diagnostic; it
			// does NOT make the envelope unparsable.
			diags.append( QStringLiteral( "%1: unusable texture path \"%2\"" )
				.arg( QLatin1String( socket ), slot.path ) );
		}
	}
	return slot;
}


PbrmMaterial pbrmParse( const QByteArray & bytes )
{
	PbrmMaterial m;

	if ( bytes.size() < 12 ) {
		m.error = QStringLiteral( "too short to hold a PBRM envelope" );
		return m;
	}
	if ( !bytes.startsWith( QByteArray( "PBRM", 4 ) ) ) {
		m.error = QStringLiteral( "bad magic (expected PBRM)" );
		return m;
	}

	const uchar * u = reinterpret_cast<const uchar *>( bytes.constData() );
	auto le32 = [u]( int off ) -> quint32 {
		return quint32( u[off] ) | ( quint32( u[off + 1] ) << 8 )
			| ( quint32( u[off + 2] ) << 16 ) | ( quint32( u[off + 3] ) << 24 );
	};

	m.envelopeVersion = int( le32( 4 ) );
	// PBRM v6 and v7 envelopes are both supported; v4/v5 files are migrated by pbrm.exe before they reach us.
	if ( m.envelopeVersion != 6 && m.envelopeVersion != 7 ) {
		m.error = QStringLiteral( "unsupported envelope version %1" ).arg( m.envelopeVersion );
		return m;
	}

	const qint64 declared = qint64( le32( 8 ) );
	if ( declared > PBRM_MAX_PAYLOAD ) {
		m.error = QStringLiteral( "payload %1 exceeds the 64 MiB cap" ).arg( declared );
		return m;
	}
	// Must consume the rest EXACTLY — truncation and trailing bytes are errors.
	if ( declared != bytes.size() - 12 ) {
		m.error = QStringLiteral( "payload size %1 does not match the %2 bytes present" )
			.arg( declared ).arg( bytes.size() - 12 );
		return m;
	}

	QJsonParseError perr {};
	const QJsonDocument doc = QJsonDocument::fromJson( bytes.mid( 12 ), &perr );
	if ( perr.error != QJsonParseError::NoError || !doc.isObject() ) {
		m.error = QStringLiteral( "malformed JSON payload: %1" ).arg( perr.errorString() );
		return m;
	}
	const QJsonObject root = doc.object();

	if ( root.value( QStringLiteral( "schema" ) ).toString() != QLatin1String( "FO4.PBRM.Material" ) ) {
		m.error = QStringLiteral( "unknown schema" );
		return m;
	}
	const QJsonValue sver = root.value( QStringLiteral( "schemaVersion" ) );
	// schemaVersion must equal the envelope version (PBRM-v6.md; FO4CS
	// PBRM.cpp:1199) -- a v5 payload in a v6 envelope is not a v6 material.
	if ( !sver.isDouble() || sver.toDouble() != double( m.envelopeVersion ) ) {
		m.error = QStringLiteral( "schemaVersion does not match envelope version %1" ).arg( m.envelopeVersion );
		return m;
	}
	m.shader = root.value( QStringLiteral( "shader" ) ).toString();
	if ( m.shader.trimmed().isEmpty() ) {
		m.error = QStringLiteral( "empty shader name" );
		return m;
	}

	// requirements: any capability we do not provide fails CLOSED. Checked before
	// the shader family so a Standard document with a future requirement is not
	// rendered as if it were plain Standard.
	const QJsonValue reqv = root.value( QStringLiteral( "requirements" ) );
	if ( reqv.isObject() ) {
		const QJsonObject req = reqv.toObject();
		for ( auto it = req.constBegin(); it != req.constEnd(); ++it ) {
			if ( !it.value().isDouble() || it.value().toInt() <= 0 ) {
				m.error = QStringLiteral( "malformed requirement version for \"%1\"" ).arg( it.key() );
				return m;
			}
			if ( !pbrmProvides( it.key(), it.value().toInt() ) ) {
				m.unsupported = true;
				m.diagnostics.append( QStringLiteral( "requires %1 v%2, not provided" )
					.arg( it.key() ).arg( it.value().toInt() ) );
			}
		}
	}

	// An unknown shader family is VALID but unsupported — never coerce it to Standard.
	const QString canon = m.shader.trimmed();
	if ( canon.compare( QLatin1String( "Standard" ), Qt::CaseInsensitive ) != 0
		&& canon.compare( QLatin1String( "Advanced Subsurface" ), Qt::CaseInsensitive ) != 0 ) {
		m.unsupported = true;
		m.diagnostics.append( QStringLiteral( "shader family \"%1\" is not in the supported slice" ).arg( m.shader ) );
	}
	m.shader = canon;

	const QJsonValue bentVal = root.value( QStringLiteral( "hlodBentNormalInNormalBA" ) );
	if ( !bentVal.isUndefined() && !bentVal.isNull() ) {
		if ( !bentVal.isBool() ) {
			m.error = QStringLiteral( "root member 'hlodBentNormalInNormalBA' must be Boolean" );
			return m;
		}
		m.hlodBentNormalInNormalBA = bentVal.toBool();
	}
	const QJsonValue skyVisVal = root.value( QStringLiteral( "hlodSkyVisPath" ) );
	if ( skyVisVal.isString() ) {
		const QString p = skyVisVal.toString().trimmed();
		if ( !p.isEmpty() ) {
			m.hlodSkyVis.enabled = true;
			m.hlodSkyVis.path = p;
			m.hlodSkyVis.pathValid = pbrmNormalisePath( p, m.hlodSkyVis.lookupPath );
			if ( !m.hlodSkyVis.pathValid ) {
				m.diagnostics.append( QStringLiteral( "hlodSkyVisPath: unusable texture path \"%1\"" ).arg( p ) );
			}
		}
	}

	// Wave 277r: PBRM v7 packed-inputs schema ("inputs" object + "textures" array)
	if ( m.envelopeVersion == 7 && root.value( QStringLiteral( "inputs" ) ).isObject() ) {
		const QJsonObject inputs = root.value( QStringLiteral( "inputs" ) ).toObject();
		const QJsonArray textures = root.value( QStringLiteral( "textures" ) ).toArray();
		auto texPathAt = [&textures]( int idx ) -> QString {
			if ( idx < 0 || idx >= textures.size() ) return QString();
			return textures.at( idx ).toString().trimmed();
		};
		auto makeV7Slot = [&]( const QString & rawPath ) -> PbrmMaterial::Slot {
			PbrmMaterial::Slot s;
			if ( rawPath.isEmpty() ) return s;
			s.enabled = true;
			s.path = rawPath;
			s.pathValid = pbrmNormalisePath( rawPath, s.lookupPath );
			if ( !s.pathValid )
				m.diagnostics.append( QStringLiteral( "v7 texture: unusable path \"%1\"" ).arg( rawPath ) );
			return s;
		};
		auto swizzleChan = []( const QString & sw ) -> int {
			const QString s = sw.trimmed().toLower();
			if ( s.startsWith( QLatin1Char( 'g' ) ) ) return 1;
			if ( s.startsWith( QLatin1Char( 'b' ) ) ) return 2;
			if ( s.startsWith( QLatin1Char( 'a' ) ) ) return 3;
			return 0;
		};
		auto inputTexIdx = [&inputs]( const char * key, QString * outSwizzle = nullptr ) -> int {
			const QJsonValue v = inputs.value( QLatin1StringView( key ) );
			if ( !v.isObject() ) return -1;
			const QJsonObject o = v.toObject();
			if ( outSwizzle )
				*outSwizzle = o.value( QStringLiteral( "swizzle" ) ).toString();
			const QJsonValue tv = o.value( QStringLiteral( "tex" ) );
			return tv.isDouble() ? tv.toInt( -1 ) : -1;
		};

		int baseIdx = inputTexIdx( "base_color" );
		int normIdx = inputTexIdx( "geometry_normal" );
		int emisIdx = inputTexIdx( "emission_color" );
		if ( baseIdx >= 0 ) m.baseColor = makeV7Slot( texPathAt( baseIdx ) );
		if ( normIdx >= 0 ) m.normal = makeV7Slot( texPathAt( normIdx ) );
		if ( emisIdx >= 0 ) m.emissive = makeV7Slot( texPathAt( emisIdx ) );

		// Find optional 3rd texture index for RMAOS if any scalar input uses a texture other than baseIdx/normIdx
		int rmaosIdx = -1;
		const char * scalarKeys[4] = { "specular_roughness", "base_metalness", "ambient_occlusion", "specular_weight" };
		for ( const char * k : scalarKeys ) {
			const int ti = inputTexIdx( k );
			if ( ti >= 0 && ti != baseIdx && ti != normIdx ) {
				rmaosIdx = ti;
				break;
			}
		}
		if ( rmaosIdx >= 0 ) m.rmaos = makeV7Slot( texPathAt( rmaosIdx ) );

		auto slotForTex = [baseIdx, normIdx, rmaosIdx]( int ti ) -> int {
			if ( ti == baseIdx && baseIdx >= 0 ) return 1;
			if ( ti == normIdx && normIdx >= 0 ) return 2;
			if ( ti == rmaosIdx && rmaosIdx >= 0 ) return 0;
			return -1;
		};

		quint32 f = 0;
		if ( m.baseColor.enabled && m.baseColor.pathValid ) {
			f |= PbrmMaterial::BaseColorTexture;
			m.overrideColor = false;
		} else {
			m.overrideColor = true;
		}
		if ( m.normal.enabled && m.normal.pathValid ) {
			f |= PbrmMaterial::NormalTexture;
			m.overrideNormal = false;
		} else {
			m.overrideNormal = true;
		}
		if ( m.rmaos.enabled && m.rmaos.pathValid )
			f |= PbrmMaterial::RmaosTexture;
		if ( m.emissive.enabled && m.emissive.pathValid ) {
			f |= PbrmMaterial::EmissiveTexture;
			m.overrideEmissiveColor = false;
		}

		QString sw;
		int ti = -1;
		quint32 swPack = 0x10000u;

		ti = inputTexIdx( "specular_roughness", &sw );
		if ( slotForTex( ti ) >= 0 ) {
			f |= PbrmMaterial::RmaosRoughness;
			m.overrideRoughness = false;
			swPack |= quint32( ( ( slotForTex( ti ) << 2 ) | swizzleChan( sw ) ) & 15 ) << 0;
		} else {
			m.overrideRoughness = true;
			m.roughness = pbrmNumber( inputs, "specular_roughness", 0.5f );
		}

		ti = inputTexIdx( "base_metalness", &sw );
		if ( slotForTex( ti ) >= 0 ) {
			f |= PbrmMaterial::RmaosMetallic;
			m.overrideMetallic = false;
			swPack |= quint32( ( ( slotForTex( ti ) << 2 ) | swizzleChan( sw ) ) & 15 ) << 4;
		} else {
			m.overrideMetallic = true;
			m.metallic = pbrmNumber( inputs, "base_metalness", 0.0f );
		}

		ti = inputTexIdx( "ambient_occlusion", &sw );
		if ( slotForTex( ti ) >= 0 ) {
			f |= PbrmMaterial::RmaosAo;
			m.overrideAo = false;
			swPack |= quint32( ( ( slotForTex( ti ) << 2 ) | swizzleChan( sw ) ) & 15 ) << 8;
		} else {
			m.overrideAo = true;
			m.ao = pbrmNumber( inputs, "ambient_occlusion", 1.0f );
		}

		ti = inputTexIdx( "specular_weight", &sw );
		if ( slotForTex( ti ) >= 0 ) {
			f |= PbrmMaterial::RmaosSpecularWeight;
			m.overrideSpecularWeight = false;
			swPack |= quint32( ( ( slotForTex( ti ) << 2 ) | swizzleChan( sw ) ) & 15 ) << 12;
		} else {
			m.overrideSpecularWeight = true;
			m.specularWeight = pbrmNumber( inputs, "specular_weight", 1.0f );
		}

		ti = inputTexIdx( "geometry_opacity", &sw );
		if ( ti >= 0 && ti == baseIdx && swizzleChan( sw ) == 3 ) {
			f |= PbrmMaterial::OpacityTexture;
			m.overrideOpacity = false;
		} else {
			m.overrideOpacity = true;
			m.opacity = pbrmNumber( inputs, "geometry_opacity", 1.0f );
		}

		m.v7Swizzle = swPack;
		m.features = f;
		m.ok = !m.unsupported;
		return m;
	}

	const QJsonObject uv = root.value( QStringLiteral( "primaryUv" ) ).toObject();
	QJsonObject vBase, vNorm, vRmaos, vEmis;
	m.baseColor = pbrmSlot( uv, "primaryBaseColor", vBase, m.diagnostics );
	m.normal    = pbrmSlot( uv, "primaryNormal", vNorm, m.diagnostics );
	m.rmaos     = pbrmSlot( uv, "primaryRmaos", vRmaos, m.diagnostics );
	m.emissive  = pbrmSlot( uv, "primaryEmissive", vEmis, m.diagnostics );

	auto samplable = []( const PbrmMaterial::Slot & s ) {
		return s.enabled && s.pathValid;
	};

	// Constants. A missing texture forces its positive overrides on, so the
	// constant applies — with the documented exemption for porosity, whose
	// absence has a meaningful derived value instead. When a slot carries a
	// valid enabled texture and the override key is omitted (sparse v6 JSON
	// emitted by pbrm.exe convert), default to sampling the map, matching the
	// editor preview (materialpreviewwidget.cpp:502-543).
	m.overrideColor = pbrmBool( vBase, "base_color_override", !samplable( m.baseColor ) ) || !samplable( m.baseColor );
	pbrmColor( vBase, "base_color", m.baseColorRGB );
	m.overrideOpacity = pbrmBool( vBase, "geometry_opacity_override", !samplable( m.baseColor ) ) || !samplable( m.baseColor );
	m.opacity = pbrmNumber( vBase, "geometry_opacity", 1.0f );
	m.diffuseRoughness = qBound( 0.0f, pbrmNumber( vBase, "base_diffuse_roughness", 0.0f ), 1.0f );

	m.overrideNormal = pbrmBool( vNorm, "geometry_normal_override", !samplable( m.normal ) ) || !samplable( m.normal );
	m.normalStrength = pbrmNumber( vNorm, "geometry_normal_strength", 1.0f );
	m.heightInBlue = pbrmBool( vNorm, "geometry_height_in_blue", false );
	m.curvatureInAlpha = vNorm.value( QStringLiteral( "geometry_normal_alpha_carries" ) ).toString()
		.compare( QLatin1String( "Curvature" ), Qt::CaseInsensitive ) == 0;
	m.cavitySpecOcclusion = pbrmNumber( vNorm, "geometry_cavity_specular_occlusion", 1.0f );

	m.overrideRoughness = pbrmBool( vRmaos, "specular_roughness_override", !samplable( m.rmaos ) ) || !samplable( m.rmaos );
	m.roughness = pbrmNumber( vRmaos, "specular_roughness", 0.5f );
	m.overrideMetallic = pbrmBool( vRmaos, "base_metalness_override", !samplable( m.rmaos ) ) || !samplable( m.rmaos );
	m.metallic = pbrmNumber( vRmaos, "base_metalness", 0.0f );
	m.overrideAo = pbrmBool( vRmaos, "ambient_occlusion_override", !samplable( m.rmaos ) ) || !samplable( m.rmaos );
	m.ao = pbrmNumber( vRmaos, "ambient_occlusion", 1.0f );
	// RMAOS alpha: the OpenPBR specular WEIGHT, [0,1], default 1, sampled only while
	// rmaos_alpha_carries is "Specular Weight" (the default) and the override is off.
	m.alphaCarries = vRmaos.value( QStringLiteral( "rmaos_alpha_carries" ) ).toString( QStringLiteral( "Specular Weight" ) );
	const bool alphaIsWeight = m.alphaCarries.compare( QLatin1String( "Specular Weight" ), Qt::CaseInsensitive ) == 0;
	const bool alphaIsPorosity = m.alphaCarries.compare( QLatin1String( "Porosity" ), Qt::CaseInsensitive ) == 0;
	m.specularWeight = qBound( 0.0f, pbrmNumber( vRmaos, "specular_weight", 1.0f ), 1.0f );
	m.overrideSpecularWeight = pbrmBool( vRmaos, "specular_weight_override", !samplable( m.rmaos ) )
		|| !samplable( m.rmaos ) || !alphaIsWeight;
	m.overridePorosity = pbrmBool( vRmaos, "porosity_override", false );
	m.porosity = pbrmNumber( vRmaos, "porosity", 0.5f );

	// Pattern B: primarySpecularColor carries the specular parameters in its
	// sparse `values`. ior / iorMax are read whether or not the slot is enabled;
	// the colour only when it is (a disabled slot is white).
	{
		QJsonObject vSpec;
		m.specularColor = pbrmSlot( uv, "primarySpecularColor", vSpec, m.diagnostics );
		{
			m.specularIor = qBound( 0.0f, pbrmNumber( vSpec, "specular_ior", 1.5f ), 1000.0f );
			m.specularIorMax = qBound( 0.0f, pbrmNumber( vSpec, "specular_ior_max", 4.25f ), 1000.0f );
			m.overrideSpecularColor = pbrmBool( vSpec, "specular_color_override", true );
			m.overrideSpecularIor = pbrmBool( vSpec, "specular_ior_override", true );
			if ( m.specularColor.enabled )
				pbrmColor( vSpec, "specular_color", m.specularTint );
			if ( m.specularColor.enabled ) {
				const bool hasMap = m.specularColor.pathValid;
				if ( hasMap && !m.overrideSpecularColor )
					m.features |= PbrmMaterial::SpecularColorTexture;
				if ( hasMap && !m.overrideSpecularIor )
					m.features |= PbrmMaterial::SpecularIorTexture;
				// overrideIor=false with no map: the editor preview packs the
				// constant as a texel over the ceiling, so it renders
				// min(ior, iorMax) (FO4CS PBRM.cpp:1002-1006).
				if ( !m.overrideSpecularIor && !hasMap )
					m.specularIor = qMin( m.specularIor, m.specularIorMax );
			}
		}
	}

	// Emission (lane PBRR4): OpenPBR emission_luminance in nits; 100 nits is linear 1.0
	// before exposure. With a map the
	// overrides default false: the map's RGB replaces the constant (ED:542-543).
	pbrmColor( vEmis, "emission_color", m.emissiveRGB );
	m.emissiveIntensity = qMax( 0.0f, pbrmNumber( vEmis, "emission_luminance", 0.0f ) ) / 100.0f;
	m.emissiveMask = qBound( 0.0f, pbrmNumber( vEmis, "emission_mask", 1.0f ), 1.0f );
	m.overrideEmissiveColor = pbrmBool( vEmis, "emission_color_override", !samplable( m.emissive ) ) || !samplable( m.emissive );
	m.overrideEmissiveMask = pbrmBool( vEmis, "emission_mask_override", !samplable( m.emissive ) ) || !samplable( m.emissive );

	// Tint masks (lane PBRR4, special layer 0 of the editor). The slot's enable is the
	// switch; a channel samples the map only with a valid path and its override off.
	{
		QJsonObject vTint;
		m.tintMask = pbrmSlot( uv, "primaryTintMask", vTint, m.diagnostics );
		m.tintEnabled = m.tintMask.enabled;
		static const char * const lc[4] = { "r", "g", "b", "a" };
		for ( int c = 0; c < 4; c++ ) {
			const QByteArray ov = QByteArray( "tint_mask_" ) + lc[c] + "_override";
			const bool over = pbrmBool( vTint, ov.constData(), true );
			m.tintUseTexture[c] = m.tintEnabled && samplable( m.tintMask ) && !over;
			m.tintMaskConst[c] = qBound( 0.0f, pbrmNumber( vTint, ( QByteArray( "tint_mask_" ) + lc[c] ).constData(), 0.0f ), 1.0f );
			pbrmColor( vTint, ( QByteArray( "tint_color_" ) + lc[c] ).constData(), m.tintColor[c] );
		}
		const QString ov = vTint.value( QStringLiteral( "tint_overlap" ) ).toString( QStringLiteral( "Normalize" ) );
		m.tintOverlap = ov == QLatin1StringView( "Add" ) ? 1 : ov == QLatin1StringView( "Priority RGBA" ) ? 2 : 0;
	}

	// Subsurface mask (primarySubsurface): _SSS map for foliage / Advanced Subsurface.
	{
		QJsonObject vSss;
		m.subsurface = pbrmSlot( uv, "primarySubsurface", vSss, m.diagnostics );
		m.subsurfaceWeight = qBound( 0.0f, pbrmNumber( vSss, "subsurface_weight", 1.0f ), 1.0f );
		m.overrideSubsurfaceWeight = pbrmBool( vSss, "subsurface_weight_override", !samplable( m.subsurface ) )
			|| !samplable( m.subsurface );
		pbrmColor( vSss, "subsurface_color", m.subsurfaceScatterTint );
		m.subsurfaceUseBaseColor = pbrmBool( vSss, "subsurface_use_base_color", false );
		m.subsurfaceBaseColorSaturation = qBound( 0.0f, pbrmNumber( vSss, "subsurface_base_color_saturation", 2.0f ), 4.0f );
		m.subsurfaceBaseColorBrightness = qBound( 0.0f, pbrmNumber( vSss, "subsurface_base_color_brightness", 1.0f ), 4.0f );
		if ( samplable( m.subsurface ) && !m.overrideSubsurfaceWeight )
			m.features |= PbrmMaterial::SubsurfaceTexture;

		/* lane IMPOSTORSSS3: OpenPBR thin-walled (notes/lodoptin1/thinwall_contract.md; the editor's load
		 * migration, wt-pbrmed-openpbr1 src/materialdocument.cpp ~1002-1065, is the reference). */
		const QJsonObject vParams = uv.value( QStringLiteral( "primarySubsurfaceParams" ) ).toObject();
		const bool paramsOn = vParams.value( QStringLiteral( "enabled" ) ).toBool( false );
		const QJsonObject pv = vParams.value( QStringLiteral( "values" ) ).toObject();
		m.subsurfaceAnisotropy = paramsOn
			? qBound( 0.0f, pbrmNumber( pv, "subsurface_scatter_anisotropy_norm", 0.5f ), 1.0f ) * 2.0f - 1.0f : 0.0f;
		/* Which files are thin-walled follows the runtime (FusionShaders wt-openpbr1 src/Materials/PBRM.cpp
		 * ~1599-1612): openPbr.geometry_thin_walled > root thinWalled (not renamed in v7) > not thin. A subsurface
		 * mode or shader name alone never makes a file thin. */
		bool hasThinKey = false, thinKey = false;
		if ( root.value( QStringLiteral( "thinWalled" ) ).isBool() ) {
			hasThinKey = true;
			thinKey = root.value( QStringLiteral( "thinWalled" ) ).toBool();
		}
		const QJsonValue gtw = root.value( QStringLiteral( "openPbr" ) ).toObject().value( QStringLiteral( "geometry_thin_walled" ) );
		if ( gtw.isBool() ) {
			hasThinKey = true;
			thinKey = gtw.toBool();
		}
		if ( hasThinKey ) {
			m.thinWalled = thinKey;
			m.thinWalledSource = thinKey ? 1 : 0;
		}
	}

	// Composition (lane PBRR4; FO4CS PBRM.cpp:654-664 + 747-757). Unknown mode names fall
	// back to the family default rather than refusing the binding.
	{
		const QJsonObject settings = root.value( QStringLiteral( "settings" ) ).toObject();
		const QJsonObject comp = settings.value( QStringLiteral( "Transparency/Composition" ) ).toObject();
		const QString mode = comp.value( QStringLiteral( "mode" ) ).toString().trimmed();
		static const char * const modes[8] = { "Opaque", "Alpha Test", "Alpha Blend", "Premultiplied",
			"Additive", "Multiply", "Physical Transmission", "Dedicated Water Pass" };
		m.composition = 0;
		for ( int k = 0; k < 8; k++ )
			if ( mode.compare( QLatin1StringView( modes[k] ), Qt::CaseInsensitive ) == 0 )
				m.composition = k;
		m.globalOpacity = qBound( 0.0f, pbrmNumber( comp, "alpha", 1.0f ), 1.0f );
		m.alphaThreshold = qBound( 0.0f, pbrmNumber( comp, "threshold", 0.5f ), 1.0f );
		m.alphaSourceConstant = comp.value( QStringLiteral( "alphaSource" ) ).toString()
			.compare( QLatin1StringView( "Constant" ), Qt::CaseInsensitive ) == 0;
		const QJsonObject depth = settings.value( QStringLiteral( "Transparency/Depth" ) ).toObject();
		m.depthWrite = pbrmBool( depth, "depthWrite", m.composition <= 1 );
		m.twoSided = pbrmBool( settings.value( QStringLiteral( "Shading/Core" ) ).toObject(), "twoSided", false );
	}

	// Derived feature mask (parser/cache bits, not the old BGSM CB2 sentinel).
	// The v6 specular-colour bits were set above.
	quint32 f = m.features;
	if ( samplable( m.baseColor ) ) {
		f |= PbrmMaterial::BaseColorTexture;
		if ( !m.overrideOpacity )
			f |= PbrmMaterial::OpacityTexture;
	}
	if ( samplable( m.normal ) ) {
		f |= PbrmMaterial::NormalTexture;
		if ( m.heightInBlue )
			f |= PbrmMaterial::NormalHeightBlue;
		if ( m.curvatureInAlpha )
			f |= PbrmMaterial::NormalCurvature;
	}
	if ( samplable( m.rmaos ) ) {
		f |= PbrmMaterial::RmaosTexture;
		if ( !m.overrideRoughness )
			f |= PbrmMaterial::RmaosRoughness;
		if ( !m.overrideMetallic )
			f |= PbrmMaterial::RmaosMetallic;
		if ( !m.overrideAo )
			f |= PbrmMaterial::RmaosAo;
		if ( !m.overrideSpecularWeight )
			f |= PbrmMaterial::RmaosSpecularWeight;
		if ( alphaIsPorosity )
			f |= PbrmMaterial::RmaosPorosity;
	}
	// the map is SAMPLED only when a channel is not overridden (FO4CS PBRM.cpp:896-897);
	// an unsampled map must not abort the binding when it fails to load
	if ( samplable( m.emissive ) && ( !m.overrideEmissiveColor || !m.overrideEmissiveMask ) )
		f |= PbrmMaterial::EmissiveTexture;
	m.features = f;

	m.ok = !m.unsupported;
	return m;
}


float pbrmIorF0( float ior )
{
	const float eta = ior > 0.0f ? ior : 0.0f;
	const float r = ( eta - 1.0f ) / ( eta + 1.0f );
	return r * r;
}


float pbrmDielectricF0( const PbrmMaterial & m )
{
	return qMin( m.specularWeight * pbrmIorF0( m.specularIor ), 1.0f );
}


PbrmMaterial pbrmParseFile( const QString & path )
{
	PbrmMaterial m;
	QFile f( path );
	if ( !f.open( QIODevice::ReadOnly ) ) {
		m.error = QStringLiteral( "cannot open \"%1\": %2" ).arg( path, f.errorString() );
		return m;
	}
	if ( f.size() > PBRM_MAX_PAYLOAD + 12 ) {
		m.error = QStringLiteral( "file larger than a PBRM envelope can be" );
		return m;
	}
	return pbrmParse( f.readAll() );
}
