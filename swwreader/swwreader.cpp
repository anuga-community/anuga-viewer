/*
  SWWReader

  Reader of SWW files from within OpenSceneGraph.

  copyright (C) 2004-2005 Geoscience Australia
*/

#include <swwreader.h>
#include <cstdlib>
#include <string>
#include <fstream>
#include <vector>
#include <algorithm>
#include <limits>
#include <netcdf.h>
#include <osg/Notify>

#include <osgDB/Registry>
#include <osgDB/ReadFile>
#include <osgDB/FileNameUtils>

#include <stdlib.h>
#include <stdio.h>
#ifdef HAVE_GDAL
#include <gdal_priv.h>
#endif

#define SAFE_DELETE_ARRAY(x) {if (x) { delete[](x); x=NULL;	}}

// Define this to use a fast square root algorithm - actual speed increases may depend on architecture
#define USE_FAST_SQRT

// compile time defaults
#define DEFAULT_CULLANGLE 85.0
#define DEFAULT_ALPHAMIN 0.8
#define DEFAULT_ALPHAMAX 1.0
#define DEFAULT_HEIGHTMIN 0.0
#define DEFAULT_HEIGHTMAX 1.0
#define DEFAULT_WETDEPTH 0.0
#define DEFAULT_BEDSLOPEOFFSET 0.0
#define DEFAULT_CULLONSTART false

#ifndef min
#define min(x, y) ((x<y) ? x:y)
#endif

#ifndef max
#define max(x, y) ((x>y) ? x:y)
#endif

#define getRange(aMin, aMax, x) { aMin = min(aMin, x);	aMax = max(aMax, x);	} 

#if 0
#include <windows.h>
#define PROFILE_BEGIN				\
	LARGE_INTEGER ticksPerSecond;	\
	LARGE_INTEGER tick_start;		\
	LARGE_INTEGER tick_end;			\
	QueryPerformanceFrequency(&ticksPerSecond);	\
	QueryPerformanceCounter(&tick_start);

#define PROFILE_END		\
	QueryPerformanceCounter(&tick_end);	\
	tick_end.QuadPart -= tick_start.QuadPart;	\
	tick_end.QuadPart /= ticksPerSecond.QuadPart/1000;	\
	printf("PROFILE(prepareTimestepImpl) %dms\n", tick_end.LowPart);
#else
#define PROFILE_BEGIN
#define PROFILE_END
#endif


// Map an EPSG code to a UTM zone + hemisphere.  Returns false if the code is not
// one of the transverse-Mercator grids we can georeference from.
//
// The Australian grids below are all "+proj=utm +south" with the same central
// meridian, scale factor and false origin as WGS 84 / UTM; only the datum (and
// hence the ellipsoid) differs, which is a few metres on the ground — well below
// map-tile resolution — so they can be treated as plain UTM south zones here.
bool SWWReader::epsgToUTM(int epsg, int& zone, bool& south, const char*& crsName)
{
	struct Range { int base, lo, hi; bool south; const char *name; };
	static const Range ranges[] = {
		{ 32600,  1, 60, false, "WGS 84 / UTM north"  },
		{ 32700,  1, 60, true,  "WGS 84 / UTM south"  },
		{  7800, 46, 59, true,  "GDA2020 / MGA"       },
		{ 28300, 48, 58, true,  "GDA94 / MGA"         },
		{ 20300, 48, 58, true,  "AGD84 / AMG"         },
		{ 20200, 48, 58, true,  "AGD66 / AMG"         },
	};

	for (const Range &r : ranges)
	{
		int z = epsg - r.base;
		if (z >= r.lo && z <= r.hi)
		{
			zone    = z;
			south   = r.south;
			crsName = r.name;
			return true;
		}
	}
	return false;
}


#ifdef USE_FAST_SQRT
inline float Math_InvSqrtFast(float x)
{
	 float xhalf = 0.5f*x;
	 int i = *(int*)&x;
	 i = 0x5f3759df - (i>>1); // "magic number" that allows us to shift the exponent.
	 x = *(float*)&i;
	 return x*(1.5f - xhalf*x*x); // Newton method for closer approximation
}

// Empty an array for refilling, keeping its storage.  These arrays hold one value
// per point or per triangle and are rebuilt for every frame: allocating new ones
// each time doubles the peak on a large mesh and gives the GPU a new buffer per frame.
template <class ArrayT>
static void recycleArray(osg::ref_ptr<ArrayT>& array, size_t capacity)
{
	if (!array.valid())
		array = new ArrayT;
	array->clear();
	array->reserve(capacity);
}


inline void Math_NormalizeFast(osg::Vec3 & aVec)
{
	aVec *= Math_InvSqrtFast(aVec*aVec);
}
#endif


// only constructor, requires netcdf file
SWWReader::SWWReader(const std::string& filename) :
	_valid(false),
	_px(NULL),
	_py(NULL),
	_pz(NULL),
	_ptime(NULL),
	_xoffset(0),
	_yoffset(0),
	_zoffset(0),
	_pmaxdepth(NULL),
	_pmaxstage(NULL),
	_flowRefSpeed(-1.0f),
	_pmaxspeed(NULL),
	_pmaxmomentum(NULL),
	_elevationAnimated(false),
	_bedslopeLoaded(false),
	_vscale(1.0f),
	_zone(-1),
	_south(false),
	_epsg(0),
	_hasCentroidData(false),
	_dataMode(DM_VERTEX),
	_stageid_c(-1), _xmomentumid_c(-1), _ymomentumid_c(-1), _zid_c(-1),
	_pstage_c(NULL), _pxmomentum_c(NULL), _pymomentum_c(NULL), _pz_c(NULL),
	_pstage_v(NULL), _pxmomentum_v(NULL), _pymomentum_v(NULL), _pz_cv(NULL)
{
PROFILE_BEGIN

	_fileChanged.watch(filename);

	// state initialization
	_state.bedslopetexturefilename = NULL;
	_state.stageoffset = 0.0f;
	_state.stageheightmax = 1.0f;

	// netcdf filename
	_state.swwfilename = new std::string(filename);

	if (load())
	{
		_valid = true;
	}

	PROFILE_END
}



SWWReader::~SWWReader()
{
	_status.push_back( nc_close(_ncid) );
	clear();
}



void SWWReader::setBedslopeTexture( std::string filename, const std::string& georefPath )
{
	osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] filename: " << filename <<  std::endl;
	_state.bedslopetexturefilename = new std::string(filename);
	_bedslopegeodata.hasData = false;

#ifdef HAVE_GDAL
	// GDAL Geospatial Image Library
	GDALDataset *pGDAL;
	GDALAllRegister();
	pGDAL = (GDALDataset *) GDALOpen( filename.c_str(), GA_ReadOnly );
	if( pGDAL == NULL )
		osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] GDAL unable to open file: " << filename <<  std::endl;
	else
	{
		osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] GDAL Driver: "
				  << pGDAL->GetDriver()->GetDescription() << "/"
				  << pGDAL->GetDriver()->GetMetadataItem( GDAL_DMD_LONGNAME )
				  << std::endl;

		_bedslopegeodata.xresolution = pGDAL->GetRasterXSize();
		_bedslopegeodata.yresolution = pGDAL->GetRasterYSize();
		osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] xresolution: " << _bedslopegeodata.xresolution <<  std::endl;
		osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] yresolution: " << _bedslopegeodata.yresolution <<  std::endl;

		// check if image contains geodata
		double geodata[6];
		if( pGDAL->GetGeoTransform( geodata ) == CE_None )
		{
			_bedslopegeodata.xorigin = geodata[0];
			_bedslopegeodata.yorigin = geodata[3];
			_bedslopegeodata.rotation = geodata[2];
			_bedslopegeodata.xpixel = geodata[1];
			_bedslopegeodata.ypixel = geodata[5];
			_bedslopegeodata.hasData = true;

			osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] xorigin: " << _bedslopegeodata.xorigin <<  std::endl;
			osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] yorigin: " << _bedslopegeodata.yorigin <<  std::endl;
			osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] xpixel: " << _bedslopegeodata.xpixel <<  std::endl;
			osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] ypixel: " << _bedslopegeodata.ypixel <<  std::endl;
			osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] rotation: " << _bedslopegeodata.rotation <<  std::endl;
		}
	}
#endif

	// Sidecar fallback: read a .georef file written by fetchMapTexture when GDAL
	// is unavailable or when the image format (e.g. JPEG) carries no geotransform.
	if (!_bedslopegeodata.hasData)
	{
		const std::string& gp = georefPath.empty() ? filename + ".georef" : georefPath;
		FILE* f = fopen(gp.c_str(), "r");
		if (f)
		{
			float xo, yo, xp, yp;
			int   xr, yr;
			if (fscanf(f, "%f %f %f %f %d %d", &xo, &yo, &xp, &yp, &xr, &yr) == 6)
			{
				_bedslopegeodata.xorigin     = xo;
				_bedslopegeodata.yorigin     = yo;
				_bedslopegeodata.xpixel      = xp;
				_bedslopegeodata.ypixel      = yp;
				_bedslopegeodata.xresolution = xr;
				_bedslopegeodata.yresolution = yr;
				_bedslopegeodata.rotation    = 0.0f;
				_bedslopegeodata.hasData     = true;
				osg::notify(osg::INFO) << "[SWWReader::setBedslopetexture] loaded .georef sidecar\n";
			}
			fclose(f);
		}
	}
}



void SWWReader::getWetStageRange(float& outMin, float& outMax)
{
	outMin =  1e30f;
	outMax = -1e30f;

	if (!_pz || _ntimesteps == 0 || _npoints == 0)
		goto fallback;

	{
		std::vector<float> buf(_npoints);

		int ncid;
		if (nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &ncid) != NC_NOERR)
			goto fallback;

		// Sample up to 20 evenly-spaced timesteps across the full simulation
		int nSamples = (int)_ntimesteps < 20 ? (int)_ntimesteps : 20;
		int step     = (int)_ntimesteps / nSamples;
		if (step < 1) step = 1;

		for (int ts = 0; ts < (int)_ntimesteps; ts += step)
		{
			size_t    start[2]  = {(size_t)ts, 0};
			size_t    count[2]  = {1, _npoints};
			ptrdiff_t stride[2] = {1, 1};
			if (nc_get_vars_float(ncid, _stageid, start, count, stride, buf.data()) != NC_NOERR)
				continue;

			for (size_t iv = 0; iv < _npoints; iv++)
			{
				if (buf[iv] - _pz[iv] > 0.001f)
				{
					if (buf[iv] < outMin) outMin = buf[iv];
					if (buf[iv] > outMax) outMax = buf[iv];
				}
			}
		}

		nc_close(ncid);
	}

	if (outMin <= outMax)
		return;

fallback:
	outMin = _state.stageoffset;
	outMax = _state.stageoffset + _state.stageheightmax;
}


osg::Image* SWWReader::getBedslopeTexture()
{
	return osgDB::readImageFile( _state.bedslopetexturefilename->c_str() );
}



osg::ref_ptr<osg::Vec2Array> SWWReader::getBedslopeTextureCoords()
{
	_bedslopetexcoords = new osg::Vec2Array;
	if( _bedslopegeodata.hasData )  // georeferenced bedslope texture
	{
		float xorigin = _bedslopegeodata.xorigin;
		float yorigin = _bedslopegeodata.yorigin;
		float xrange = _bedslopegeodata.xpixel * _bedslopegeodata.xresolution;
		float yrange = _bedslopegeodata.ypixel * _bedslopegeodata.yresolution;
		for( unsigned int iv=0; iv < _npoints; iv++ )
			_bedslopetexcoords->push_back( osg::Vec2( (_px[iv] + _xllcorner - xorigin)/xrange, 
																	1.0 - (_py[iv] + _yllcorner - yorigin)/yrange ) );
	}
	else
	{
		// decaled using (x,y) locations scaled by extents into range [0,1]
		for( unsigned int iv=0; iv < _npoints; iv++ )
			_bedslopetexcoords->push_back( osg::Vec2( (_px[iv]-_xoffset)*_xscale, (_py[iv]-_yoffset)*_yscale ) );
	}

	return _bedslopetexcoords;
}


void SWWReader::getTerrainBoundsUTM(double& xmin, double& xmax, double& ymin, double& ymax) const
{
	xmin = xmax = _px[0] + _xllcorner;
	ymin = ymax = _py[0] + _yllcorner;
	for (size_t i = 1; i < _npoints; ++i)
	{
		double x = _px[i] + _xllcorner;
		double y = _py[i] + _yllcorner;
		if (x < xmin) xmin = x;
		if (x > xmax) xmax = x;
		if (y < ymin) ymin = y;
		if (y > ymax) ymax = y;
	}
}


float SWWReader::getActualMaxDepth()
{
	if (!_pmaxdepth || _npoints == 0) return 0.0f;
	float v = 0.0f;
	for (size_t i = 0; i < _npoints; i++) if (_pmaxdepth[i] > v) v = _pmaxdepth[i];
	return v;
}

float SWWReader::getActualMaxSpeed()
{
	if (!_pmaxspeed || _npoints == 0) return 0.0f;
	float v = 0.0f;
	for (size_t i = 0; i < _npoints; i++) if (_pmaxspeed[i] > v) v = _pmaxspeed[i];
	return v;
}

float SWWReader::getActualMaxMomentum()
{
	if (!_pmaxmomentum || _npoints == 0) return 0.0f;
	float v = 0.0f;
	for (size_t i = 0; i < _npoints; i++) if (_pmaxmomentum[i] > v) v = _pmaxmomentum[i];
	return v;
}

bool SWWReader::getFlowSamples(std::vector<FlowSample>& out, float minDepth)
{
	out.clear();
	if (!_pvolumes || !_px || !_py || _nvolumes == 0) return false;

	// the same source loadStageVertexArray() used for this timestep
	bool useCentroid = (_dataMode != DM_VERTEX) && _hasCentroidData;
	bool centroidMom = useCentroid && _pstage_c && _pxmomentum_c && _pymomentum_c &&
	                   _xmomentumid_c >= 0 && _ymomentumid_c >= 0;
	bool vertexMom   = _pstage && _pxmomentum && _pymomentum && _pz;
	if (!centroidMom && !vertexMom) return false;

	out.reserve(_nvolumes / 2);
	for (size_t it = 0; it < _nvolumes; it++)
	{
		unsigned int a = _pvolumes[3*it+0], b = _pvolumes[3*it+1], c = _pvolumes[3*it+2];
		float stage, bed, uh, vh;
		if (centroidMom)
		{
			stage = _pstage_c[it];
			bed   = _pz_c ? _pz_c[it] : (_pz[a] + _pz[b] + _pz[c]) / 3.0f;
			uh    = _pxmomentum_c[it];
			vh    = _pymomentum_c[it];
		}
		else
		{
			stage = (_pstage[a] + _pstage[b] + _pstage[c]) / 3.0f;
			bed   = (_pz[a] + _pz[b] + _pz[c]) / 3.0f;
			uh    = (_pxmomentum[a] + _pxmomentum[b] + _pxmomentum[c]) / 3.0f;
			vh    = (_pymomentum[a] + _pymomentum[b] + _pymomentum[c]) / 3.0f;
		}
		float depth = stage - bed;
		if (!(depth >= minDepth) || depth <= 0.0f) continue;

		FlowSample s;
		s.x = ((_px[a] + _px[b] + _px[c]) / 3.0f - _xoffset) * _scale - _xcenter;
		s.y = ((_py[a] + _py[b] + _py[c]) / 3.0f - _yoffset) * _scale - _ycenter;
		s.z = (stage - _zoffset) * _scale - _zcenter;
		{
			float ax = (_px[b] - _px[a]) * _scale, ay = (_py[b] - _py[a]) * _scale;
			float bx = (_px[c] - _px[a]) * _scale, by = (_py[c] - _py[a]) * _scale;
			s.size = sqrt(fabs(ax * by - ay * bx));   // sqrt(2 x area)
			unsigned int abc[3] = { a, b, c };
			for (int q = 0; q < 3; q++)
			{
				s.tx[q] = (_px[abc[q]] - _xoffset) * _scale - _xcenter;
				s.ty[q] = (_py[abc[q]] - _yoffset) * _scale - _ycenter;
			}
		}
		s.u = uh / depth;
		s.v = vh / depth;
		if (!(s.u == s.u) || !(s.v == s.v)) continue;   // NaN guard
		out.push_back(s);
	}
	return true;
}


bool SWWReader::getFlowThroughLine(const std::vector<osg::Vec3>& aModelPts,
                                   osg::ref_ptr<osg::FloatArray> aQ, size_t& aCrossed)
{
	aCrossed = 0;
	aQ->clear();
	if (aModelPts.size() < 2 || !_pvolumes || !_px || !_py) return false;
	if (!_pxmomentum || !_pymomentum) return false;   // file holds no vertex momentum

	// the triangles each segment crosses, with the length inside and the segment's normal
	struct Crossing { unsigned int tri; double len, nx, ny; };
	std::vector<double> xs(aModelPts.size()), ys(aModelPts.size());
	for (size_t k = 0; k < aModelPts.size(); k++) modelToFileXY(aModelPts[k], xs[k], ys[k]);
	std::vector<LineSpan> spans;
	lineSpans(xs, ys, spans);
	std::vector<Crossing> crossings;
	for (size_t s = 0; s < spans.size(); s++)
	{
		size_t k = spans[s].seg;
		double dx = xs[k + 1] - xs[k], dy = ys[k + 1] - ys[k], seglen = sqrt(dx * dx + dy * dy);
		Crossing cr = { spans[s].tri, (spans[s].thi - spans[s].tlo) * seglen, dy / seglen, -dx / seglen };   // anuga_core: right-hand normal
		crossings.push_back(cr);
	}
	aCrossed = crossings.size();
	if (crossings.empty()) return false;

	// momentum time series at every vertex those triangles use, read once each
	std::vector<unsigned int> nodes;
	for (size_t k = 0; k < crossings.size(); k++)
		for (int c = 0; c < 3; c++) nodes.push_back(_pvolumes[3*crossings[k].tri + c]);
	std::sort(nodes.begin(), nodes.end());
	nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());

	_status.push_back( nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &_ncid) );
	if (this->_statusHasError()) return false;
	const ptrdiff_t stride[2] = {1, 1};
	size_t T = _ntimesteps;
	std::vector<float> uh(nodes.size() * T), vh(nodes.size() * T);
	for (size_t n = 0; n < nodes.size(); n++)
	{
		size_t start[2] = {0, nodes[n]};
		size_t count[2] = {T, 1};
		_status.push_back(nc_get_vars_float(_ncid, _xmomentumid, start, count, stride, &uh[n * T]));
		_status.push_back(nc_get_vars_float(_ncid, _ymomentumid, start, count, stride, &vh[n * T]));
	}
	_status.push_back(nc_close(_ncid));
	if (this->_statusHasError()) return false;

	aQ->assign(T, 0.0f);
	std::vector<double> q(T, 0.0);
	for (size_t k = 0; k < crossings.size(); k++)
	{
		const Crossing& cr = crossings[k];
		size_t idx[3];
		for (int c = 0; c < 3; c++)
			idx[c] = std::lower_bound(nodes.begin(), nodes.end(), _pvolumes[3*cr.tri + c]) - nodes.begin();
		for (size_t t = 0; t < T; t++)
		{
			double u = (uh[idx[0]*T + t] + uh[idx[1]*T + t] + uh[idx[2]*T + t]) / 3.0;
			double w = (vh[idx[0]*T + t] + vh[idx[1]*T + t] + vh[idx[2]*T + t]) / 3.0;
			q[t] += (u * cr.nx + w * cr.ny) * cr.len;
		}
	}
	for (size_t t = 0; t < T; t++) (*aQ)[t] = (float)q[t];
	return true;
}


void SWWReader::lineSpans(const std::vector<double>& xs, const std::vector<double>& ys, std::vector<LineSpan>& out)
{
	out.clear();
	if (!_pvolumes || !_px || !_py) return;
	for (size_t k = 0; k + 1 < xs.size(); k++)
	{
		double x0 = xs[k], y0 = ys[k], x1 = xs[k + 1], y1 = ys[k + 1];
		double dx = x1 - x0, dy = y1 - y0;
		if (dx * dx + dy * dy <= 0.0) continue;
		double bxmin = (std::min)(x0, x1), bxmax = (std::max)(x0, x1);
		double bymin = (std::min)(y0, y1), bymax = (std::max)(y0, y1);

		for (unsigned int it = 0; it < _nvolumes; it++)
		{
			unsigned int v[3] = { _pvolumes[3*it], _pvolumes[3*it+1], _pvolumes[3*it+2] };
			double tx[3], ty[3];
			for (int c = 0; c < 3; c++) { tx[c] = _px[v[c]]; ty[c] = _py[v[c]]; }
			if ((std::max)(tx[0], (std::max)(tx[1], tx[2])) < bxmin || (std::min)(tx[0], (std::min)(tx[1], tx[2])) > bxmax ||
			    (std::max)(ty[0], (std::max)(ty[1], ty[2])) < bymin || (std::min)(ty[0], (std::min)(ty[1], ty[2])) > bymax)
				continue;
			// clip the segment to the triangle: inside every edge's half-plane
			double orient = (tx[1] - tx[0]) * (ty[2] - ty[0]) - (ty[1] - ty[0]) * (tx[2] - tx[0]);
			if (orient == 0.0) continue;
			double sgn = orient > 0.0 ? 1.0 : -1.0;
			double tlo = 0.0, thi = 1.0;
			for (int e = 0; e < 3 && tlo < thi; e++)
			{
				double ex = tx[(e+1)%3] - tx[e], ey = ty[(e+1)%3] - ty[e];
				double a = sgn * (ex * (y0 - ty[e]) - ey * (x0 - tx[e]));
				double b = sgn * (ex * dy - ey * dx);
				if (b == 0.0) { if (a < 0.0) thi = -1.0; continue; }
				double tc = -a / b;
				if (b > 0.0) { if (tc > tlo) tlo = tc; }
				else         { if (tc < thi) thi = tc; }
			}
			if (thi - tlo <= 1e-12) continue;
			LineSpan sp = { it, k, tlo, thi };
			out.push_back(sp);
		}
	}
}


bool SWWReader::readNodeSeries(int varid, const std::vector<unsigned int>& nodes, std::vector<float>& out)
{
	size_t T = _ntimesteps, N = nodes.size();
	out.assign(N * T, 0.0f);
	_status.push_back( nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &_ncid) );
	if (this->_statusHasError()) return false;
	const ptrdiff_t stride[2] = {1, 1};
	if (N * 4 < _npoints)
	{
		// few vertices: one column read each
		for (size_t n = 0; n < N; n++)
		{
			size_t start[2] = {0, nodes[n]};
			size_t count[2] = {T, 1};
			_status.push_back(nc_get_vars_float(_ncid, varid, start, count, stride, &out[n * T]));
		}
	}
	else
	{
		// many (a long section on a small mesh): whole frames are quicker
		std::vector<float> frame(_npoints);
		for (size_t t = 0; t < T; t++)
		{
			size_t start[2] = {t, 0};
			size_t count[2] = {1, _npoints};
			_status.push_back(nc_get_vars_float(_ncid, varid, start, count, stride, frame.data()));
			for (size_t n = 0; n < N; n++) out[n * T + t] = frame[nodes[n]];
		}
	}
	_status.push_back(nc_close(_ncid));
	return !this->_statusHasError();
}


bool SWWReader::getSection(const std::vector<osg::Vec3>& aModelPts, SectionProfile& aOut, size_t& aCrossed)
{
	aCrossed = 0;
	aOut.dist.clear(); aOut.ground.clear(); aOut.stage.clear();
	aOut.T = _ntimesteps; aOut.bedAnimated = _elevationAnimated; aOut.length = 0.0f;
	if (aModelPts.size() < 2 || !_pvolumes || !_px || !_py || !_pz) return false;

	std::vector<double> xs(aModelPts.size()), ys(aModelPts.size()), cum(aModelPts.size(), 0.0);
	for (size_t k = 0; k < aModelPts.size(); k++)
	{
		modelToFileXY(aModelPts[k], xs[k], ys[k]);
		if (k > 0) cum[k] = cum[k - 1] + sqrt((xs[k] - xs[k-1]) * (xs[k] - xs[k-1]) + (ys[k] - ys[k-1]) * (ys[k] - ys[k-1]));
	}
	aOut.length = (float)cum.back();
	std::vector<LineSpan> spans;
	lineSpans(xs, ys, spans);
	aCrossed = spans.size();
	if (spans.empty()) return false;

	// two samples per span, where the line enters and leaves the triangle,
	// with the triangle's barycentric weights there
	struct Sample { double d; bool entry; unsigned int tri; double w[3]; };
	std::vector<Sample> samples;
	for (size_t s = 0; s < spans.size(); s++)
	{
		const LineSpan& sp = spans[s];
		size_t k = sp.seg;
		double seglen = cum[k + 1] - cum[k];
		unsigned int v[3] = { _pvolumes[3*sp.tri], _pvolumes[3*sp.tri+1], _pvolumes[3*sp.tri+2] };
		double ax = _px[v[0]], ay = _py[v[0]], bx = _px[v[1]], by = _py[v[1]], cx = _px[v[2]], cy = _py[v[2]];
		double det = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
		for (int e = 0; e < 2; e++)
		{
			double t = e == 0 ? sp.tlo : sp.thi;
			double x = xs[k] + t * (xs[k + 1] - xs[k]), y = ys[k] + t * (ys[k + 1] - ys[k]);
			Sample sm;
			sm.d = cum[k] + t * seglen;
			sm.entry = (e == 0);
			sm.tri = sp.tri;
			sm.w[0] = ((by - cy) * (x - cx) + (cx - bx) * (y - cy)) / det;
			sm.w[1] = ((cy - ay) * (x - cx) + (ax - cx) * (y - cy)) / det;
			sm.w[2] = 1.0 - sm.w[0] - sm.w[1];
			samples.push_back(sm);
		}
	}
	// along the line; at a shared edge the triangle being left comes first,
	// so a jump between triangles (unsmoothed data) draws as a step
	std::stable_sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) {
		if (a.d != b.d) return a.d < b.d;
		return !a.entry && b.entry;
	});

	std::vector<unsigned int> nodes;
	for (size_t s = 0; s < spans.size(); s++)
		for (int c = 0; c < 3; c++) nodes.push_back(_pvolumes[3*spans[s].tri + c]);
	std::sort(nodes.begin(), nodes.end());
	nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());

	size_t T = _ntimesteps;
	std::vector<float> st, zt;
	if (!readNodeSeries(_stageid, nodes, st)) return false;
	if (_elevationAnimated)
	{
		if (!readNodeSeries(_zid, nodes, zt)) return false;
	}
	else
	{
		_status.push_back( nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &_ncid) );
		if (this->_statusHasError()) return false;
		_status.push_back( nc_get_var_float(_ncid, _zid, _pz) );
		_status.push_back( nc_close(_ncid) );
		if (this->_statusHasError()) return false;
		zt.resize(nodes.size());
		for (size_t n = 0; n < nodes.size(); n++) zt[n] = _pz[nodes[n]];
	}

	// the sample list, with a NaN break wherever the line is off the mesh
	const float nan = std::numeric_limits<float>::quiet_NaN();
	std::vector<const Sample*> order;
	std::vector<double> dist;
	double reach = -1.0;   // furthest distance covered by a triangle so far
	for (size_t i = 0; i < samples.size(); i++)
	{
		const Sample& sm = samples[i];
		if (sm.entry && reach >= 0.0 && sm.d > reach + 1e-6 * (1.0 + aOut.length))
		{
			order.push_back(NULL);
			dist.push_back(0.5 * (reach + sm.d));
		}
		order.push_back(&sm);
		dist.push_back(sm.d);
		if (!sm.entry && sm.d > reach) reach = sm.d;
	}
	size_t N = order.size();
	aOut.dist.resize(N);
	for (size_t i = 0; i < N; i++) aOut.dist[i] = (float)dist[i];
	aOut.stage.assign(T * N, nan);
	aOut.ground.assign(_elevationAnimated ? T * N : N, nan);
	for (size_t i = 0; i < N; i++)
	{
		const Sample* sm = order[i];
		if (!sm) continue;
		size_t idx[3];
		for (int c = 0; c < 3; c++)
			idx[c] = std::lower_bound(nodes.begin(), nodes.end(), _pvolumes[3*sm->tri + c]) - nodes.begin();
		for (size_t t = 0; t < T; t++)
		{
			double w = 0.0;
			for (int c = 0; c < 3; c++) w += sm->w[c] * st[idx[c] * T + t];
			aOut.stage[t * N + i] = (float)w;
		}
		if (_elevationAnimated)
			for (size_t t = 0; t < T; t++)
			{
				double z = 0.0;
				for (int c = 0; c < 3; c++) z += sm->w[c] * zt[idx[c] * T + t];
				aOut.ground[t * N + i] = (float)z;
			}
		else
		{
			double z = 0.0;
			for (int c = 0; c < 3; c++) z += sm->w[c] * zt[idx[c]];
			aOut.ground[i] = (float)z;
		}
	}
	return true;
}


void SWWReader::getModelXYBounds(float& xmin, float& xmax, float& ymin, float& ymax)
{
	xmin = ymin = 1e30f;
	xmax = ymax = -1e30f;
	if (!_px || !_py) { xmin = xmax = ymin = ymax = 0.0f; return; }
	for (size_t i = 0; i < _npoints; i++)
	{
		float x = (_px[i] - _xoffset) * _scale - _xcenter;
		float y = (_py[i] - _yoffset) * _scale - _ycenter;
		if (x < xmin) xmin = x;
		if (x > xmax) xmax = x;
		if (y < ymin) ymin = y;
		if (y > ymax) ymax = y;
	}
}


float SWWReader::getFlowReferenceSpeed()
{
	if (_flowRefSpeed > 0.0f) return _flowRefSpeed;
	float ref = 0.0f;
	if (_pmaxspeed && _npoints > 0)
	{
		std::vector<float> v;
		v.reserve(_npoints);
		for (size_t i = 0; i < _npoints; i++)
			if (_pmaxspeed[i] > 1e-6f && _pmaxspeed[i] == _pmaxspeed[i]) v.push_back(_pmaxspeed[i]);
		if (!v.empty())
		{
			size_t k = (size_t)(0.95 * (v.size() - 1));
			std::nth_element(v.begin(), v.begin() + k, v.end());
			ref = v[k];
		}
	}
	if (!(ref > 0.0f)) ref = _state.speedmax > 0.0f ? _state.speedmax : 1.0f;
	_flowRefSpeed = ref;
	return ref;
}


bool SWWReader::loadBedslopeVertexArray(unsigned int aIndex)
{
	// netcdf open
	_status.push_back( nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &_ncid) );
	if (this->_statusHasError())
	{
		return false;
	}

	float * pz = loadBedslopeZ(aIndex);
	assert(pz);

	getBedslopeBoundingVolume(pz);

	// bedslope vertex array, shifting and scaling vertices to unit cube
	// centred about the origin
	recycleArray(_bedslopevertices, _npoints);

	for (unsigned int iv=0; iv < _npoints; iv++)
	{
		_bedslopevertices->push_back( osg::Vec3( (_px[iv]-_xoffset)*_scale - _xcenter, 
															  (_py[iv]-_yoffset)*_scale - _ycenter, 
															  (pz[iv]-_zoffset)*_scale - _zcenter - DEFAULT_BEDSLOPEOFFSET) );
	}

	// calculate bedslope primitive normal and centroid arrays
	// the per-triangle arrays depend on these vertices, so rebuild them on next request
	_bedslopenormals = NULL;
	_bedslopecentroids = NULL;

	for (unsigned int iv=0; iv < _nvolumes; iv++)
	{
		if ((_pvolumes[3*iv+0] >= _npoints) || (_pvolumes[3*iv+1] >= _npoints) || (_pvolumes[3*iv+2] >= _npoints))
		{
			// data out of bounds
			_status.push_back( nc_close(_ncid) );
			return false;
		}
	}

	_status.push_back( nc_close(_ncid) );

	if (_statusHasError())
	{
		return false;
	}

	_bedslopevertices->dirty();

	return true;
}


// Measured peaks on synthetic meshes of 4M and 16M triangles while stepping through frames.
static const unsigned long long LOAD_BYTES_PER_TRIANGLE    = 125;
static const unsigned long long FACETED_BYTES_PER_TRIANGLE = 200;
static const unsigned long long LOAD_BYTES_BASE            = 200ULL * 1024 * 1024;


unsigned long long SWWReader::estimateLoadBytes(const std::string& filename)
{
	int ncid, dimid;
	size_t nvolumes = 0;
	if (nc_open(filename.c_str(), NC_NOWRITE, &ncid) != NC_NOERR)
		return 0;

	int status = nc_inq_dimid(ncid, "number_of_volumes", &dimid);
	if (status == NC_NOERR)
		status = nc_inq_dimlen(ncid, dimid, &nvolumes);
	nc_close(ncid);

	if (status != NC_NOERR)
		return 0;
	return LOAD_BYTES_BASE + LOAD_BYTES_PER_TRIANGLE * nvolumes;
}


unsigned long long SWWReader::availableMemoryBytes()
{
	unsigned long long kb = 0;
	std::ifstream meminfo("/proc/meminfo");
	std::string key;
	while (meminfo >> key)
	{
		if (key == "MemAvailable:")
		{
			meminfo >> kb;
			break;
		}
		meminfo.ignore(256, '\n');
	}
	return kb * 1024;
}


unsigned long long SWWReader::facetedExtraBytes() const
{
	return FACETED_BYTES_PER_TRIANGLE * _nvolumes;
}


void SWWReader::computeBedslopePrimitiveArrays()
{
	_bedslopenormals = new osg::Vec3Array;
	_bedslopecentroids = new osg::Vec3Array;
	_bedslopenormals->reserve(_nvolumes);
	_bedslopecentroids->reserve(_nvolumes);

	osg::Vec3 v1, v2, v3, side1, side2, nrm;
	for (unsigned int iv=0; iv < _nvolumes; iv++)
	{
		v1 = _bedslopevertices->at(_pvolumes[3*iv+0]);
		v2 = _bedslopevertices->at(_pvolumes[3*iv+1]);
		v3 = _bedslopevertices->at(_pvolumes[3*iv+2]);

		side1 = v2 - v1;
		side2 = v3 - v2;
		side1.z() *= _vscale;
		side2.z() *= _vscale;
		nrm = side1^side2;
		nrm.normalize();
		nrm.z() *= _vscale;  // pre-correct for GL inverse-transpose of scale(1,1,vscale)

		_bedslopenormals->push_back( nrm );
		_bedslopecentroids->push_back( (v1+v2+v3)/3.0 );
	}
}


osg::ref_ptr<osg::Vec3Array> SWWReader::getBedslopeNormalArray()
{
	if (!_bedslopenormals.valid() && _bedslopevertices.valid())
		computeBedslopePrimitiveArrays();
	return _bedslopenormals;
}


osg::ref_ptr<osg::Vec3Array> SWWReader::getBedslopeCentroidArray()
{
	if (!_bedslopecentroids.valid() && _bedslopevertices.valid())
		computeBedslopePrimitiveArrays();
	return _bedslopecentroids;
}


bool SWWReader::loadStageVertexArray(unsigned int index)
{
	PROFILE_BEGIN

	assert(_bedslopevertices);

	size_t start[2], count[2], iv;
	const ptrdiff_t stride[2] = {1,1};
	start[0] = index;
	start[1] = 0;
	count[0] = 1;
	count[1] = _npoints;

	// netcdf open
	_status.push_back( nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &_ncid) );
	if (this->_statusHasError())
	{
		return false;
	}

	// --- Check that the stage data hasn't shrunk
	size_t npoints = 0;
	_status.push_back( nc_inq_dimlen(_ncid, _npointsid, &npoints) );
	if (_statusHasError() || (npoints != _npoints))
	{
		// Our indices will not be out of bounds
		osg::notify(osg::FATAL) << "File changes have made it invalid! Please wait." <<  std::endl;
		return false;
	}

		// empty array for storing list of steep triangles
		osg::ref_ptr<osg::IntArray> steeptri = new osg::IntArray;

	bool useCentroid = (_dataMode != DM_VERTEX) && _hasCentroidData;
	if (useCentroid)
	{
		size_t cstart[2] = {index, 0};
		size_t ccount[2] = {1, _nvolumes};
		_status.push_back(nc_get_vars_float(_ncid, _stageid_c, cstart, ccount, stride, _pstage_c));
		if (_xmomentumid_c >= 0 && _pxmomentum_c)
			_status.push_back(nc_get_vars_float(_ncid, _xmomentumid_c, cstart, ccount, stride, _pxmomentum_c));
		if (_ymomentumid_c >= 0 && _pymomentum_c)
			_status.push_back(nc_get_vars_float(_ncid, _ymomentumid_c, cstart, ccount, stride, _pymomentum_c));
		_status.push_back(nc_close(_ncid));

		expandCentroidsToVertices(_pstage_c, _pstage_v);
		if (_xmomentumid_c >= 0 && _pxmomentum_c && _pxmomentum_v)
			expandCentroidsToVertices(_pxmomentum_c, _pxmomentum_v);
		if (_ymomentumid_c >= 0 && _pymomentum_c && _pymomentum_v)
			expandCentroidsToVertices(_pymomentum_c, _pymomentum_v);
	}
	else
	{
		_status.push_back(nc_get_vars_float(_ncid, _stageid, start, count, stride, _pstage));
		if (_pxmomentum && _pymomentum)
		{
			_status.push_back(nc_get_vars_float(_ncid, _xmomentumid, start, count, stride, _pxmomentum));
			_status.push_back(nc_get_vars_float(_ncid, _ymomentumid, start, count, stride, _pymomentum));
		}
		_status.push_back(nc_close(_ncid));
	}

	// Pointer aliasing: same geometry/colour loop works for both vertex and centroid modes
	const float* stage_p = useCentroid ? _pstage_v : _pstage;
	const float* uh_p    = useCentroid ? _pxmomentum_v : _pxmomentum;
	const float* vh_p    = useCentroid ? _pymomentum_v : _pymomentum;
	const float* z_p     = (useCentroid && _pz_cv) ? _pz_cv : _pz;

	// load stage vertex array, scaling and shifting vertices to lie in the unit cube
	recycleArray(_stagevertices, _npoints);

	ColorMode cm0 = _state.colorMode;
	bool isMaxMode = (cm0 == CM_MAX_DEPTH || cm0 == CM_MAX_SPEED ||
	                  cm0 == CM_MAX_MOMENTUM || cm0 == CM_MAX_STAGE) && _pmaxstage;
	for (iv=0; iv < _npoints; iv++)
	{
		float stage_z = isMaxMode ? _pmaxstage[iv] : stage_p[iv];
		_stagevertices->push_back( osg::Vec3( (_px[iv]-_xoffset)*_scale - _xcenter,
														  (_py[iv]-_yoffset)*_scale - _ycenter,
														  (stage_z-_zoffset)*_scale - _zcenter) );
	}

	// stage index, per primitive normal and centroid arrays
	recycleArray(_stageprimitivenormals, _nvolumes);
	osg::Vec3 v1b, v2b, v3b;
	osg::Vec3 v1s, v2s, v3s;
	osg::Vec3 side1, side2, nrm;
	unsigned int v1index, v2index, v3index;

	// cullangle given in degrees, test is against dot product
	float cullthreshold = cos(osg::DegreesToRadians(_state.cullangle));

	// over all stage triangles
	for (iv=0; iv < _nvolumes; iv++)
	{
		v1index = _pvolumes[3*iv+0];
		v2index = _pvolumes[3*iv+1];
		v3index = _pvolumes[3*iv+2];

		v1s = _stagevertices->at(v1index);
		v2s = _stagevertices->at(v2index);
		v3s = _stagevertices->at(v3index);

		// current triangle primitive normal in world-space (z scaled for correct direction)
		side1 = v2s - v1s;
		side2 = v3s - v2s;
		side1.z() *= _vscale;
		side2.z() *= _vscale;
		nrm = side1^side2;
		nrm.normalize();

		// store world-space normal (z pre-correction applied at per-vertex stage)
		_stageprimitivenormals->push_back( nrm );

		// identify steep triangles, store index
		if( fabs(nrm * osg::Vec3f(0,0,1)) < cullthreshold )
			steeptri->push_back( iv );
	}

	// Alpha: either wetdepth ramp (real metres) or legacy height ramp (model units).
	// wetdepth > 0: alpha ramps linearly from 0 at dry to alphamax at wetdepth metres,
	//               then stays at alphamax above that depth.
	// wetdepth == 0: alpha = alphamin + (alphamax-alphamin)*(height-hmin)/(hmax-hmin),
	//                clamped to [0, alphamax], where height is in model units.
	float alpha, height, alphascale;
	alphascale = (_state.alphamax - _state.alphamin) / (_state.heightmax - _state.heightmin);
	recycleArray(_stagecolors, _npoints);
	for (iv=0; iv < _npoints; iv++)
	{
		float depth_m = stage_p[iv] - z_p[iv];

		// In centroid mode, averaged centroid stage bleeds positive depth onto dry boundary
		// vertices. Use the minimum adjacent centroid depth for dry masking instead: a vertex
		// is only opaque when every surrounding centroid is wet.
		float depth_for_alpha = depth_m;
		if (useCentroid && _pstage_c && _pz_c)
		{
			const unsigned int* tris = _connectivityTriangles.data() + _connectivityOffsets[iv];
			const size_t ntris = _connectivityOffsets[iv+1] - _connectivityOffsets[iv];
			if (ntris > 0)
			{
				float min_d = _pstage_c[tris[0]] - _pz_c[tris[0]];
				for (size_t j = 1; j < ntris; j++)
				{
					float d = _pstage_c[tris[j]] - _pz_c[tris[j]];
					if (d < min_d) min_d = d;
				}
				depth_for_alpha = min_d;
			}
		}

		if (_state.wetdepth > 0.0f)
		{
			// Ramp from 0 (dry) to alphamin (deep water) over the wetdepth range.
			// alphamin controls deep-water opacity; alphamax is unused in this mode.
			if (depth_for_alpha <= 0.0f)
				alpha = 0.0f;
			else if (depth_for_alpha < _state.wetdepth)
				alpha = (depth_for_alpha / _state.wetdepth) * _state.alphamin;
			else
				alpha = _state.alphamin;
		}
		else
		{
			// In centroid mode, suppress vertices whose minimum adjacent centroid depth
			// is non-positive before falling through to the height-based alpha ramp.
			if (useCentroid && depth_for_alpha <= 0.0f)
			{
				alpha = 0.0f;
			}
			else
			{
				height = _stagevertices->at(iv).z() - _bedslopevertices->at(iv).z();
				if (height < _state.heightmin)
					alpha = 0.0f;
				else
				{
					alpha = alphascale * (height - _state.heightmin) + _state.alphamin;
					if (alpha > _state.alphamax)
						alpha = _state.alphamax;
				}
			}
		}

	  {
		ColorMode cm = _state.colorMode;

		if (cm == CM_BLUE)
		{
			// flat steel-blue: natural water look, no rainbow gradient
			_stagecolors->push_back( osg::Vec4( 0.40f, 0.52f, 0.70f, alpha ) );
		}
		else
		{
			float intens = 0.0f;
			if (cm == CM_MAX_DEPTH || cm == CM_MAX_SPEED || cm == CM_MAX_MOMENTUM || cm == CM_MAX_STAGE)
			{
				if (cm == CM_MAX_DEPTH)
					intens = _pmaxdepth ? min(1.0f, _pmaxdepth[iv] / _state.heightmax) : 0.0f;
				else if (cm == CM_MAX_SPEED)
					intens = _pmaxspeed ? min(1.0f, _pmaxspeed[iv] / _state.speedmax) : 0.0f;
				else if (cm == CM_MAX_MOMENTUM)
					intens = _pmaxmomentum ? min(1.0f, _pmaxmomentum[iv] / _state.momentummax) : 0.0f;
				else  // CM_MAX_STAGE: absolute elevation mapped to [stageoffset, stageoffset+stageheightmax]
					intens = _pmaxstage ? min(1.0f, max(0.0f, (_pmaxstage[iv] - _state.stageoffset) / _state.stageheightmax)) : 0.0f;
			}
			else if (cm == CM_DEPTH)
			{
				intens = (depth_m > 0.001f) ? min(1.0f, depth_m / _state.heightmax) : 0.0f;
			}
			else if (cm == CM_STAGE)
			{
				intens = (depth_m > 0.001f) ? min(1.0f, max(0.0f, (stage_p[iv] - _state.stageoffset) / _state.stageheightmax)) : 0.0f;
			}
			else if (uh_p && vh_p)
			{
				if (cm == CM_SPEED)
				{
					if (depth_m > 0.001f)
						intens = min(1.0f, sqrt(uh_p[iv]*uh_p[iv]+vh_p[iv]*vh_p[iv]) / depth_m / _state.speedmax);
				}
				else  // CM_MOMENTUM
				{
					intens = min(1.0f, sqrt(uh_p[iv]*uh_p[iv]+vh_p[iv]*vh_p[iv]) / _state.momentummax);
				}
			}
			_stagecolors->push_back( osg::Vec4( intens, (0.5f-fabs(intens-0.5f))*2, 1.0f-intens, alpha ) );
		}
	  }
	}

	// steep triangle vertices should have alpha=0, overwrite such vertex colours
	if( _state.culling )
	{
		//std::cout << "culling on step: " << index << "  steeptris: " << steeptri->size() << std::endl;
		for (iv=0; iv < steeptri->size() ; iv++)
		{
			int tri = steeptri->at(iv);
			v1index = _pvolumes[3*tri+0];
			v2index = _pvolumes[3*tri+1];
			v3index = _pvolumes[3*tri+2];

			_stagecolors->at(v1index) = osg::Vec4( 1, 1, 1, 0 );
			_stagecolors->at(v2index) = osg::Vec4( 1, 1, 1, 0 );
			_stagecolors->at(v3index) = osg::Vec4( 1, 1, 1, 0 );
		}
	}

	// Build per-triangle flat colours for DM_CENTROID_FACETED mode
	if (_dataMode == DM_CENTROID_FACETED && _hasCentroidData && _pstage_c && _pz_c)
	{
		recycleArray(_faceted_stagecolors, _nvolumes);
		_faceted_stagecolors->resize(_nvolumes);

		ColorMode cm = _state.colorMode;

		for (unsigned int it = 0; it < _nvolumes; it++)
		{
			float stage_c = _pstage_c[it];
			float z_c     = _pz_c[it];
			float depth_m = stage_c - z_c;

			float alpha;
			if (_state.wetdepth > 0.0f)
			{
				if (depth_m <= 0.0f)
					alpha = 0.0f;
				else if (depth_m < _state.wetdepth)
					alpha = (depth_m / _state.wetdepth) * _state.alphamin;
				else
					alpha = _state.alphamin;
			}
			else
			{
				if (depth_m <= 0.0f)
					alpha = 0.0f;
				else
				{
					float h = depth_m * _scale;  // model-unit depth
					if (h < _state.heightmin)
						alpha = 0.0f;
					else
					{
						alpha = alphascale * (h - _state.heightmin) + _state.alphamin;
						if (alpha > _state.alphamax)
							alpha = _state.alphamax;
					}
				}
			}

			osg::Vec4 col;
			if (cm == CM_BLUE)
			{
				col.set(0.40f, 0.52f, 0.70f, alpha);
			}
			else
			{
				float intens = 0.0f;
				if (cm == CM_MAX_DEPTH || cm == CM_MAX_SPEED || cm == CM_MAX_MOMENTUM || cm == CM_MAX_STAGE)
				{
					v1index = _pvolumes[3*it+0];
					v2index = _pvolumes[3*it+1];
					v3index = _pvolumes[3*it+2];
					if (cm == CM_MAX_DEPTH && _pmaxdepth)
						intens = min(1.0f, (_pmaxdepth[v1index]+_pmaxdepth[v2index]+_pmaxdepth[v3index]) / 3.0f / _state.heightmax);
					else if (cm == CM_MAX_SPEED && _pmaxspeed)
						intens = min(1.0f, (_pmaxspeed[v1index]+_pmaxspeed[v2index]+_pmaxspeed[v3index]) / 3.0f / _state.speedmax);
					else if (cm == CM_MAX_MOMENTUM && _pmaxmomentum)
						intens = min(1.0f, (_pmaxmomentum[v1index]+_pmaxmomentum[v2index]+_pmaxmomentum[v3index]) / 3.0f / _state.momentummax);
					else if (cm == CM_MAX_STAGE && _pmaxstage)
						intens = min(1.0f, max(0.0f, ((_pmaxstage[v1index]+_pmaxstage[v2index]+_pmaxstage[v3index]) / 3.0f - _state.stageoffset) / _state.stageheightmax));
				}
				else if (cm == CM_DEPTH)
				{
					intens = (depth_m > 0.001f) ? min(1.0f, depth_m / _state.heightmax) : 0.0f;
				}
				else if (cm == CM_STAGE)
				{
					intens = (depth_m > 0.001f) ? min(1.0f, max(0.0f, (stage_c - _state.stageoffset) / _state.stageheightmax)) : 0.0f;
				}
				else if (_pxmomentum_c && _pymomentum_c)
				{
					float uh = _pxmomentum_c[it];
					float vh = _pymomentum_c[it];
					if (cm == CM_SPEED)
					{
						if (depth_m > 0.001f)
							intens = min(1.0f, sqrt(uh*uh+vh*vh) / depth_m / _state.speedmax);
					}
					else  // CM_MOMENTUM
					{
						intens = min(1.0f, sqrt(uh*uh+vh*vh) / _state.momentummax);
					}
				}
				col.set(intens, (0.5f-fabs(intens-0.5f))*2.0f, 1.0f-intens, alpha);
			}

			(*_faceted_stagecolors)[it] = col;
		}

		// Cull steep triangles
		if (_state.culling)
		{
			for (size_t k = 0; k < steeptri->size(); k++)
				(*_faceted_stagecolors)[steeptri->at(k)] = osg::Vec4(1, 1, 1, 0);
		}
	}
	else
	{
		_faceted_stagecolors = NULL;
	}

	// per-vertex normals calculated as average of primitive normals
	// from contributing triangles
	recycleArray(_stagevertexnormals, _npoints);

	int num_shared_triangles, triangle_index;
	for (iv=0; iv < _npoints; iv++)
	{
		nrm.set(0,0,0);
		num_shared_triangles = (int)(_connectivityOffsets[iv+1] - _connectivityOffsets[iv]);	// There may be 2-7 triangles sharing a vertex

		for (int i=0; i<num_shared_triangles; i++ )
		{
			triangle_index = _connectivityTriangles[_connectivityOffsets[iv] + i];
			nrm += _stageprimitivenormals->at(triangle_index);
		}

		nrm = nrm / num_shared_triangles;  // average
		nrm.normalize();
		nrm.z() *= _vscale;  // pre-correct for GL inverse-transpose of scale(1,1,vscale)

		_stagevertexnormals->push_back(nrm);
	}

	// the arrays were refilled in place, so their vertex buffers need re-uploading
	_stagevertices->dirty();
	_stagevertexnormals->dirty();
	_stagecolors->dirty();

	PROFILE_END

	return true;
}


void SWWReader::expandCentroidsToVertices(const float* src, float* dst)
{
	for (size_t iv = 0; iv < _npoints; iv++)
	{
		const unsigned int* tris = _connectivityTriangles.data() + _connectivityOffsets[iv];
		int n = (int)(_connectivityOffsets[iv+1] - _connectivityOffsets[iv]);
		if (n == 0) { dst[iv] = 0.0f; continue; }
		float sum = 0.0f;
		for (int k = 0; k < n; k++)
			sum += src[tris[k]];
		dst[iv] = sum / n;
	}
}


bool SWWReader::getTimeSeries(unsigned int aPolyIndex, TimeSeriesType aPlotType, osg::ref_ptr<osg::FloatArray> aData)
{
	PROFILE_BEGIN

	const ptrdiff_t stride[2] = {1,1};

	// netcdf open
	_status.push_back( nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &_ncid) );
	if (this->_statusHasError()) return false;

	aData->resize(_ntimesteps);

	if ((_dataMode != DM_VERTEX) && _hasCentroidData)
	{
		// Read centroid column for this polygon directly
		size_t cstart[2] = {0, aPolyIndex};
		size_t ccount[2] = {_ntimesteps, 1};

		switch (aPlotType)
		{
			case TSTYPE_STAGE:
			default:
				_status.push_back(nc_get_vars_float(_ncid, _stageid_c, cstart, ccount, stride, (float*)aData->getDataPointer()));
				break;

			case TSTYPE_DEPTH:
				_status.push_back(nc_get_vars_float(_ncid, _stageid_c, cstart, ccount, stride, (float*)aData->getDataPointer()));
				if (_pz_c)
				{
					float bed_z = _pz_c[aPolyIndex];
					for (int i = 0; i < (int)aData->size(); i++)
						aData->at(i) = osg::maximum(0.0f, aData->at(i) - bed_z);
				}
				break;

			case TSTYPE_MOMENTUM_MAGNITUDE:
				if (_xmomentumid_c >= 0 && _ymomentumid_c >= 0)
				{
					osg::ref_ptr<osg::FloatArray> xmom = new osg::FloatArray(_ntimesteps);
					osg::ref_ptr<osg::FloatArray> ymom = new osg::FloatArray(_ntimesteps);
					_status.push_back(nc_get_vars_float(_ncid, _xmomentumid_c, cstart, ccount, stride, (float*)xmom->getDataPointer()));
					_status.push_back(nc_get_vars_float(_ncid, _ymomentumid_c, cstart, ccount, stride, (float*)ymom->getDataPointer()));
					for (int i = 0; i < (int)aData->size(); i++)
						aData->at(i) = sqrt(xmom->at(i)*xmom->at(i) + ymom->at(i)*ymom->at(i));
				}
				break;

			case TSTYPE_SPEED:
				if (_xmomentumid_c >= 0 && _ymomentumid_c >= 0 && _pz_c)
				{
					osg::ref_ptr<osg::FloatArray> xmom = new osg::FloatArray(_ntimesteps);
					osg::ref_ptr<osg::FloatArray> ymom = new osg::FloatArray(_ntimesteps);
					_status.push_back(nc_get_vars_float(_ncid, _stageid_c,     cstart, ccount, stride, (float*)aData->getDataPointer()));
					_status.push_back(nc_get_vars_float(_ncid, _xmomentumid_c, cstart, ccount, stride, (float*)xmom->getDataPointer()));
					_status.push_back(nc_get_vars_float(_ncid, _ymomentumid_c, cstart, ccount, stride, (float*)ymom->getDataPointer()));
					float bed_z = _pz_c[aPolyIndex];
					for (int i = 0; i < (int)aData->size(); i++)
					{
						float depth = aData->at(i) - bed_z;
						if (depth > 0.001f)
						{
							float mom = sqrt(xmom->at(i)*xmom->at(i) + ymom->at(i)*ymom->at(i));
							aData->at(i) = mom / depth;
						}
						else
							aData->at(i) = 0.0f;
					}
				}
				break;
		}
	}
	else
	{
		// Vertex mode: read data at the first vertex of the clicked triangle
		int stage_index = _pvolumes[aPolyIndex*3];
		size_t start[2] = {0, (size_t)stage_index};
		size_t count[2] = {_ntimesteps, 1};

		switch (aPlotType)
		{
			case TSTYPE_MOMENTUM_MAGNITUDE:
			{
				if (_pxmomentum && _pymomentum)
				{
					osg::ref_ptr<osg::FloatArray> xmom = new osg::FloatArray(_ntimesteps);
					osg::ref_ptr<osg::FloatArray> ymom = new osg::FloatArray(_ntimesteps);
					_status.push_back(nc_get_vars_float(_ncid, _xmomentumid, start, count, stride, (float*)xmom->getDataPointer()));
					_status.push_back(nc_get_vars_float(_ncid, _ymomentumid, start, count, stride, (float*)ymom->getDataPointer()));
					for (int i = 0; i < (int)aData->size(); i++)
						aData->at(i) = sqrt(xmom->at(i)*xmom->at(i) + ymom->at(i)*ymom->at(i));
				}
				break;
			}

			case TSTYPE_STAGE:
			default:
				_status.push_back(nc_get_vars_float(_ncid, _stageid, start, count, stride, (float*)aData->getDataPointer()));
				break;

			case TSTYPE_DEPTH:
				_status.push_back(nc_get_vars_float(_ncid, _stageid, start, count, stride, (float*)aData->getDataPointer()));
				{
					float bed_z = _pz[stage_index];
					for (int i = 0; i < (int)aData->size(); i++)
						aData->at(i) = osg::maximum(0.0f, aData->at(i) - bed_z);
				}
				break;

			case TSTYPE_SPEED:
				if (_pxmomentum && _pymomentum)
				{
					osg::ref_ptr<osg::FloatArray> xmom = new osg::FloatArray(_ntimesteps);
					osg::ref_ptr<osg::FloatArray> ymom = new osg::FloatArray(_ntimesteps);
					_status.push_back(nc_get_vars_float(_ncid, _stageid,     start, count, stride, (float*)aData->getDataPointer()));
					_status.push_back(nc_get_vars_float(_ncid, _xmomentumid, start, count, stride, (float*)xmom->getDataPointer()));
					_status.push_back(nc_get_vars_float(_ncid, _ymomentumid, start, count, stride, (float*)ymom->getDataPointer()));
					float bed_z = _pz[stage_index];
					for (int i = 0; i < (int)aData->size(); i++)
					{
						float depth = aData->at(i) - bed_z;
						if (depth > 0.001f)
						{
							float mom = sqrt(xmom->at(i)*xmom->at(i) + ymom->at(i)*ymom->at(i));
							aData->at(i) = mom / depth;
						}
						else
							aData->at(i) = 0.0f;
					}
				}
				break;
		}
	}

	_status.push_back( nc_close(_ncid) );

	if (_statusHasError())
		return false;

	PROFILE_END

	return true;
}



bool SWWReader::_statusHasError()
{
	bool haserror = false;  // assume success, trap failure

	std::vector<int>::iterator iter;
	for (iter=_status.begin(); iter != _status.end(); iter++)
	{
		if (*iter != NC_NOERR)
		{
			osg::notify(osg::FATAL) << "Error: " << nc_strerror(*iter) <<  std::endl;
			haserror = true;
			nc_close(_ncid);
			break;
		}
	}

	// on return start gathering result values afresh
	_status.clear();

	return haserror;
}


bool SWWReader::refresh()
{
	if (_fileChanged.isChanged())
	{
		// Preserve user-adjusted colour range across reload; load() calls
		// loadBedslopeVertexArray(0) with _bedslopeLoaded=false which would
		// otherwise overwrite stageoffset/stageheightmax with raw terrain bounds.
		float savedOffset    = _state.stageoffset;
		float savedHeightMax = _state.stageheightmax;
		clear();
		bool result = load();
		if (result)
		{
			_state.stageoffset    = savedOffset;
			_state.stageheightmax = savedHeightMax;
		}
		return result;
	}

	return true;
}


void SWWReader::clear()
{
	_valid = false;
	_bedslopeLoaded = false;

	SAFE_DELETE_ARRAY(_pxmomentum);
	SAFE_DELETE_ARRAY(_pymomentum);
	SAFE_DELETE_ARRAY(_px);
	SAFE_DELETE_ARRAY(_py);
	SAFE_DELETE_ARRAY(_pz);
	SAFE_DELETE_ARRAY(_ptime);
	SAFE_DELETE_ARRAY(_pvolumes);
	SAFE_DELETE_ARRAY(_pstage);
	SAFE_DELETE_ARRAY(_pmaxdepth);
	SAFE_DELETE_ARRAY(_pmaxstage);
	SAFE_DELETE_ARRAY(_pmaxspeed);
	_flowRefSpeed = -1.0f;
	SAFE_DELETE_ARRAY(_pmaxmomentum);

	SAFE_DELETE_ARRAY(_pstage_c);
	SAFE_DELETE_ARRAY(_pxmomentum_c);
	SAFE_DELETE_ARRAY(_pymomentum_c);
	SAFE_DELETE_ARRAY(_pz_c);
	SAFE_DELETE_ARRAY(_pstage_v);
	SAFE_DELETE_ARRAY(_pxmomentum_v);
	SAFE_DELETE_ARRAY(_pymomentum_v);
	SAFE_DELETE_ARRAY(_pz_cv);
	_hasCentroidData = false;
	_dataMode        = DM_VERTEX;
	_faceted_stagecolors = NULL;
}


bool SWWReader::load()
{
	if (!_state.swwfilename)
	{
		return false;
	}

	// netcdf open
	_status.push_back( nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &_ncid) );
	if (this->_statusHasError())
	{
		return false;
	}

	// dimension ids
	_status.push_back( nc_inq_dimid(_ncid, "number_of_volumes", &_nvolumesid) );
	_status.push_back( nc_inq_dimid(_ncid, "number_of_vertices", &_nverticesid) );
	_status.push_back( nc_inq_dimid(_ncid, "number_of_points", &_npointsid) );
	_status.push_back( nc_inq_dimid(_ncid, "number_of_timesteps", &_ntimestepsid) );
	if (this->_statusHasError()) return false;

	// dimension values
	_status.push_back( nc_inq_dimlen(_ncid, _nvolumesid, &_nvolumes) );
	_status.push_back( nc_inq_dimlen(_ncid, _nverticesid, &_nvertices) );
	_status.push_back( nc_inq_dimlen(_ncid, _npointsid, &_npoints) );
	_status.push_back( nc_inq_dimlen(_ncid, _ntimestepsid, &_ntimesteps) );
	if (this->_statusHasError()) return false;

	// variable ids
	_status.push_back( nc_inq_varid (_ncid, "x", &_xid) );
	_status.push_back( nc_inq_varid (_ncid, "y", &_yid) );

	if (nc_inq_varid (_ncid, "elevation", &_zid) != NC_NOERR)
	{
		// If we failed to find the elevation var, this is likely to be an old-style file.
		osg::notify(osg::INFO) << "[SWWReader] Warning: variable 'elevation' not found. Trying old format 'z' instead." << std::endl;
		_status.push_back( nc_inq_varid (_ncid, "z", &_zid) );
	}
	else
	{
		// now we check for multiple bedslope frames
		int num_dims;
		_status.push_back(nc_inq_varndims(_ncid, _zid, &num_dims));
		if (num_dims == 2)
		{
			osg::notify(osg::INFO) << "[SWWReader] Animated elevation data found. " << std::endl;
			_elevationAnimated = true;
		}
		else
		{
			osg::notify(osg::INFO) << "[SWWReader] Static elevation data only. " <<  std::endl;
			assert(num_dims == 1 && "Wrong num of dimensions for elevation data - unknown file format!");
		}

		_status.push_back( NC_NOERR );
	}

	_status.push_back( nc_inq_varid (_ncid, "volumes", &_volumesid) );
	_status.push_back( nc_inq_varid (_ncid, "time", &_timeid) );
	_status.push_back( nc_inq_varid (_ncid, "stage", &_stageid) );
	if (this->_statusHasError())
	{
		return false;
	}

	// --- Look for momentum data
	if ((nc_inq_varid (_ncid, "xmomentum", &_xmomentumid) != NC_NOERR) ||
		(nc_inq_varid (_ncid, "ymomentum", &_ymomentumid) != NC_NOERR)) 
	{
		osg::notify(osg::INFO) << "[SWWReader] No momentum data found." << std::endl;
		_pxmomentum = NULL;
		_pymomentum = NULL;
	}
	else
	{
		_pxmomentum = new float[_npoints];
		_pymomentum = new float[_npoints];
	}


	// allocation of variable arrays, destructor responsible for cleanup
	_px = new float[_npoints];
	_py = new float[_npoints];
	_pz = new float[_npoints];	// bedslope z

	_ptime = new float[_ntimesteps];
	_pvolumes = new unsigned int[_nvertices * _nvolumes];
	_pstage = new float[_npoints];

	// loading variables from netcdf file
	_status.push_back( nc_get_var_float (_ncid, _xid, _px) );  // x vertices
	_status.push_back( nc_get_var_float (_ncid, _yid, _py) );  // y vertices
	
	_status.push_back( nc_get_var_float (_ncid, _timeid, _ptime) );  // time array
	_status.push_back( nc_get_var_int (_ncid, _volumesid, (int *) _pvolumes) );  // triangle indices

	if (this->_statusHasError()) return false;


	osg::notify(osg::INFO) << "[SWWReader] number of volumes: " << _nvolumes <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] number of vertices: " << _nvertices <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] number of points: " << _npoints <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] number of timesteps: " << _ntimesteps <<  std::endl;

	// Georeference offset and UTM zone — must be read before nc_close
	_xllcorner = 0.0;
	_yllcorner = 0.0;
	{
		float xll, yll;
		if (nc_get_att_float(_ncid, NC_GLOBAL, "xllcorner", &xll) == NC_NOERR &&
		    nc_get_att_float(_ncid, NC_GLOBAL, "yllcorner", &yll) == NC_NOERR)
		{
			_xllcorner = xll;
			_yllcorner = yll;
			osg::notify(osg::INFO) << "[SWWReader] xllcorner: " << _xllcorner << std::endl;
			osg::notify(osg::INFO) << "[SWWReader] yllcorner: " << _yllcorner << std::endl;
		}
	}

	// ANUGA describes the projection with a set of global attributes: `zone` and
	// `hemisphere`, and — from the versions that grew Geo_reference.epsg — an
	// `epsg` code.  Prefer the EPSG code when it resolves, because it pins down
	// the hemisphere as well as the zone, and because ANUGA only back-fills
	// `zone` for WGS 84 UTM codes: a GDA2020 / MGA file arrives here carrying
	// epsg=7856 with zone=-1, which is otherwise indistinguishable from a model
	// with no georeferencing at all.
	_zone = -1;
	_south = false;
	_epsg = 0;
	{
		int zoneVal = -1;
		nc_get_att_int(_ncid, NC_GLOBAL, "zone", &zoneVal);   // left as -1 if absent

		// ANUGA writes `epsg` as an integer, but accept the "EPSG:7856" text form
		// too since other tools that produce SWW files do write it that way.
		nc_type epsgType;
		if (nc_inq_atttype(_ncid, NC_GLOBAL, "epsg", &epsgType) == NC_NOERR)
		{
			if (epsgType == NC_CHAR)
			{
				size_t len = 0;
				if (nc_inq_attlen(_ncid, NC_GLOBAL, "epsg", &len) == NC_NOERR && len > 0)
				{
					std::string text(len, '\0');
					if (nc_get_att_text(_ncid, NC_GLOBAL, "epsg", &text[0]) == NC_NOERR)
					{
						size_t digit = text.find_first_of("0123456789");
						if (digit != std::string::npos)
							_epsg = atoi(text.c_str() + digit);
					}
				}
			}
			else
			{
				int epsgVal = 0;
				if (nc_get_att_int(_ncid, NC_GLOBAL, "epsg", &epsgVal) == NC_NOERR)
					_epsg = epsgVal;
			}
		}

		int epsgZone = 0; bool epsgSouth = false; const char *crsName = "";
		bool epsgUsable = (_epsg > 0) && epsgToUTM(_epsg, epsgZone, epsgSouth, crsName);

		if (epsgUsable)
		{
			_zone = epsgZone;
			_south = epsgSouth;
			osg::notify(osg::INFO) << "[SWWReader] EPSG:" << _epsg << " (" << crsName
			                       << ") -> UTM zone " << _zone << (_south ? "S" : "N") << std::endl;

			if (zoneVal > 0 && zoneVal != epsgZone)
				osg::notify(osg::WARN) << "[SWWReader] zone attribute (" << zoneVal
				                       << ") disagrees with EPSG:" << _epsg
				                       << "; using the EPSG code" << std::endl;
		}
		else if (zoneVal > 0)
		{
			_zone = zoneVal;

			// `hemisphere` is text ("southern"/"northern").  Older files omit it, so
			// fall back to the UTM false northing, which is 10 000 000 m in the
			// southern hemisphere and 0 in the northern.
			size_t hemLen = 0;
			double falseNorthing = 0.0;
			if (nc_inq_attlen(_ncid, NC_GLOBAL, "hemisphere", &hemLen) == NC_NOERR && hemLen > 0)
			{
				std::string hem(hemLen, '\0');
				nc_get_att_text(_ncid, NC_GLOBAL, "hemisphere", &hem[0]);
				_south = (hem[0] == 'S' || hem[0] == 's');
			}
			else if (nc_get_att_double(_ncid, NC_GLOBAL, "false_northing", &falseNorthing) == NC_NOERR)
				_south = (falseNorthing > 0.0);

			osg::notify(osg::INFO) << "[SWWReader] UTM zone: " << _zone << (_south ? "S" : "N") << std::endl;
		}
		else if (_epsg > 0)
			osg::notify(osg::WARN) << "[SWWReader] EPSG:" << _epsg
			                       << " is not a UTM grid this viewer can map — no map tiles."
			                       << "  Override with -epsg if the model really is UTM." << std::endl;
	}

	// --- Look for centroid per-timestep data (optional: stage_c, xmomentum_c, ymomentum_c, elevation_c)
	_hasCentroidData = false;
	_stageid_c = _xmomentumid_c = _ymomentumid_c = _zid_c = -1;
	if (nc_inq_varid(_ncid, "stage_c", &_stageid_c) == NC_NOERR)
	{
		_hasCentroidData = true;
		nc_inq_varid(_ncid, "xmomentum_c", &_xmomentumid_c);
		nc_inq_varid(_ncid, "ymomentum_c",  &_ymomentumid_c);
		nc_inq_varid(_ncid, "elevation_c",  &_zid_c);

		_pstage_c = new float[_nvolumes];
		_pstage_v = new float[_npoints];
		if (_xmomentumid_c >= 0) { _pxmomentum_c = new float[_nvolumes]; _pxmomentum_v = new float[_npoints]; }
		if (_ymomentumid_c >= 0) { _pymomentum_c = new float[_nvolumes]; _pymomentum_v = new float[_npoints]; }
		if (_zid_c >= 0)
		{
			_pz_c  = new float[_nvolumes];
			_pz_cv = new float[_npoints];
			// elevation_c may be static (1-D: number_of_volumes) or animated
			// (2-D: number_of_timesteps x number_of_volumes). Reading the whole
			// variable with nc_get_var_float would overflow the single-timestep
			// _pz_c buffer for animated files, so read only the first record.
			int zc_ndims = 0;
			nc_inq_varndims(_ncid, _zid_c, &zc_ndims);
			if (zc_ndims == 2)
			{
				size_t zc_start[2] = {0, 0};
				size_t zc_count[2] = {1, _nvolumes};
				nc_get_vara_float(_ncid, _zid_c, zc_start, zc_count, _pz_c);
			}
			else
			{
				nc_get_var_float(_ncid, _zid_c, _pz_c);
			}
		}
		osg::notify(osg::INFO) << "[SWWReader] centroid per-timestep data found." << std::endl;
	}

	// sww file can optionally contain a bedslope texture image filename,
	// stored as a global text attribute. Must be read before nc_close.
	size_t attlen; // length of text attribute (if it exists)
	if( nc_inq_attlen(_ncid, NC_GLOBAL, "texture", &attlen) != NC_ENOTATT && attlen > 0 )
	{
		// netcdf text attributes are not null-terminated; size the buffer to
		// attlen and read exactly that many bytes (writing through an empty
		// string's c_str() would overflow its internal storage).
		std::string texfilename(attlen, '\0');
		if( nc_get_att_text(_ncid, NC_GLOBAL, "texture", &texfilename[0]) == NC_NOERR )
		{
			osg::notify(osg::INFO) << "[SWWReader] embedded image filename: " << texfilename <<  std::endl;

			// if sww isn't in current directory, need to prepend sww path to the bedslope texture
			if( osgDB::getFilePath(*_state.swwfilename) == "" )
			{
				setBedslopeTexture(texfilename);
			}
			else
			{
				setBedslopeTexture( osgDB::getFilePath(*_state.swwfilename) + std::string("/") + texfilename);
			}
		}
	}

	// --- close file, we have finished with it
	_status.push_back( nc_close(_ncid) );



	// alpha-scaling defaults, can be overridden after construction by command line parameters
	_state.alphamin = DEFAULT_ALPHAMIN;
	_state.alphamax = DEFAULT_ALPHAMAX;
	_state.heightmin = DEFAULT_HEIGHTMIN;
	_state.heightmax = DEFAULT_HEIGHTMAX;
	_state.wetdepth = DEFAULT_WETDEPTH;

	// steepness culling default, can be overridden after construction by command line parameter
	_state.cullangle = DEFAULT_CULLANGLE;
	_state.culling = DEFAULT_CULLONSTART;

	_state.colorMode = CM_MOMENTUM;
	_state.speedmax = 5.0f;    // m/s at which speed colormap saturates
	_state.momentummax = 2.0f; // m²/s at which momentum colormap saturates

	// loop index
	size_t iv;
	// vertex indices
	unsigned int v1index, v2index, v3index;

	// compute triangle connectivity, a list (indexed by vertex number) 
	// of lists (indices of triangles sharing this vertex)
	// First count the triangles at each vertex, then fill each vertex's range.
	_connectivityOffsets.assign(_npoints + 1, 0);
	for (iv=0; iv < _nvolumes*_nvertices; iv++)
	{
		if (_pvolumes[iv] < _npoints)
			_connectivityOffsets[_pvolumes[iv] + 1]++;
	}
	for (iv=0; iv < _npoints; iv++)
		_connectivityOffsets[iv + 1] += _connectivityOffsets[iv];

	_connectivityTriangles.resize(_connectivityOffsets[_npoints]);
	{
		std::vector<size_t> next(_connectivityOffsets.begin(), _connectivityOffsets.end() - 1);
		for (iv=0; iv < _nvolumes; iv++)
		{
			v1index = _pvolumes[3*iv+0];
			v2index = _pvolumes[3*iv+1];
			v3index = _pvolumes[3*iv+2];

			if (v1index<_npoints)
				_connectivityTriangles[next[v1index]++] = iv;

			if (v2index<_npoints)
				_connectivityTriangles[next[v2index]++] = iv;

			if (v3index<_npoints)
				_connectivityTriangles[next[v3index]++] = iv;
		}
	}


	// Expand static centroid elevation to per-vertex now that connectivity is ready
	if (_pz_c && _pz_cv)
		expandCentroidsToVertices(_pz_c, _pz_cv);

	// bedslope index array, pvolumes array indexes into x, y and z
	_bedslopeindices = new osg::DrawElementsUInt(osg::PrimitiveSet::TRIANGLES, _nvolumes*_nvertices);
	for (iv=0; iv < _nvolumes*_nvertices; iv++)
		(*_bedslopeindices)[iv] = _pvolumes[iv];


	if (_statusHasError())
	{
		return false;
	}

	// Load initial frame
	loadBedslopeVertexArray(0);

	// Pre-compute per-vertex maxima — use precomputed centroid values from
	// the SWW file if available, otherwise scan all timesteps.
	if (!tryLoadCentroidMaxima())
		computeMaxima();

	return true;
}


bool SWWReader::tryLoadCentroidMaxima()
{
	int ncid;
	if (nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &ncid) != NC_NOERR)
		return false;

	// All four centroid max variables must be present; bail if any is missing.
	int id_ms, id_md, id_msp, id_mu;
	if (nc_inq_varid(ncid, "max_stage_c", &id_ms)  != NC_NOERR ||
	    nc_inq_varid(ncid, "max_depth_c", &id_md)  != NC_NOERR ||
	    nc_inq_varid(ncid, "max_speed_c", &id_msp) != NC_NOERR ||
	    nc_inq_varid(ncid, "max_uh_c",    &id_mu)  != NC_NOERR)
	{
		nc_close(ncid);
		return false;
	}

	// Read one value per triangle (centroid quantities).
	std::vector<float> cstage(_nvolumes);
	std::vector<float> cdepth(_nvolumes);
	std::vector<float> cspeed(_nvolumes);
	std::vector<float> cuh(_nvolumes);

	if (nc_get_var_float(ncid, id_ms,  cstage.data()) != NC_NOERR ||
	    nc_get_var_float(ncid, id_md,  cdepth.data()) != NC_NOERR ||
	    nc_get_var_float(ncid, id_msp, cspeed.data()) != NC_NOERR ||
	    nc_get_var_float(ncid, id_mu,  cuh.data())    != NC_NOERR)
	{
		nc_close(ncid);
		return false;
	}
	nc_close(ncid);

	// Expand centroid values to per-vertex by averaging over the triangles
	// that share each vertex (uses the connectivity built just before this call).
	_pmaxstage    = new float[_npoints]();
	_pmaxdepth    = new float[_npoints]();
	_pmaxspeed    = new float[_npoints]();
	_pmaxmomentum = new float[_npoints]();

	std::vector<int> cnt(_npoints, 0);
	for (size_t tri = 0; tri < _nvolumes; tri++)
	{
		for (int k = 0; k < 3; k++)
		{
			unsigned int vi = _pvolumes[3*tri + k];
			if (vi < _npoints)
			{
				_pmaxstage[vi]    += cstage[tri];
				_pmaxdepth[vi]    += cdepth[tri];
				_pmaxspeed[vi]    += cspeed[tri];
				_pmaxmomentum[vi] += cuh[tri];
				cnt[vi]++;
			}
		}
	}

	for (size_t iv = 0; iv < _npoints; iv++)
	{
		if (cnt[iv] > 0)
		{
			float inv = 1.0f / cnt[iv];
			_pmaxstage[iv]    *= inv;
			_pmaxdepth[iv]    *= inv;
			_pmaxspeed[iv]    *= inv;
			_pmaxmomentum[iv] *= inv;
		}
		if (_pmaxdepth[iv] < 0.0f)
			_pmaxdepth[iv] = 0.0f;
	}

	osg::notify(osg::INFO) << "[SWWReader] loaded precomputed centroid maxima from SWW file" << std::endl;
	return true;
}


void SWWReader::computeMaxima()
{
	_pmaxdepth    = new float[_npoints]();
	_pmaxstage    = new float[_npoints];
	_pmaxspeed    = new float[_npoints]();
	_pmaxmomentum = new float[_npoints]();

	// Initialise max stage to a very negative value so any real stage wins
	for (size_t iv = 0; iv < _npoints; iv++)
		_pmaxstage[iv] = -1e30f;

	size_t start[2] = {0, 0};
	size_t count[2] = {1, _npoints};
	const ptrdiff_t stride[2] = {1, 1};

	int ncid;
	if (nc_open(_state.swwfilename->c_str(), NC_NOWRITE, &ncid) != NC_NOERR)
		return;

	for (size_t t = 0; t < _ntimesteps; t++)
	{
		start[0] = t;
		nc_get_vars_float(ncid, _stageid, start, count, stride, _pstage);

		bool hasMom = (_pxmomentum && _pymomentum);
		if (hasMom)
		{
			nc_get_vars_float(ncid, _xmomentumid, start, count, stride, _pxmomentum);
			nc_get_vars_float(ncid, _ymomentumid, start, count, stride, _pymomentum);
		}

		for (size_t iv = 0; iv < _npoints; iv++)
		{
			float depth = _pstage[iv] - _pz[iv];
			if (depth > _pmaxdepth[iv])    _pmaxdepth[iv] = depth;
			if (_pstage[iv] > _pmaxstage[iv]) _pmaxstage[iv] = _pstage[iv];

			if (hasMom)
			{
				float mom = sqrt(_pxmomentum[iv]*_pxmomentum[iv] + _pymomentum[iv]*_pymomentum[iv]);
				if (mom > _pmaxmomentum[iv]) _pmaxmomentum[iv] = mom;
				if (depth > 0.001f)
				{
					float spd = mom / depth;
					if (spd > _pmaxspeed[iv]) _pmaxspeed[iv] = spd;
				}
			}
		}
	}

	nc_close(ncid);

	// Floor negative max depths at zero (never-flooded cells)
	for (size_t iv = 0; iv < _npoints; iv++)
		if (_pmaxdepth[iv] < 0.0f) _pmaxdepth[iv] = 0.0f;

	osg::notify(osg::INFO) << "[SWWReader] computeMaxima done" << std::endl;
}


float SWWReader::getTime(unsigned int index)
{
	if ((!_ptime) || (index >= getNumberOfTimesteps()))
	{
		// invalid data
		return 0.0f;
	}

	return *(_ptime+index);
}


void SWWReader::getBedslopeBoundingVolume(const float * aZ)
{
	// bedslope range and resultant scale factors (note, these don't take into
	// account any xllcorner, yllcorner offsets - used during texture coord assignment)
	float xmin, xmax, xrange;
	float ymin, ymax, yrange;
	float zmin, zmax, zrange;
	float aspect_ratio;

	assert(aZ);

	xmin = xmax = _px[0];
	ymin = ymax = _py[0];
	zmin = zmax =  aZ[0];
	for(unsigned int iv=1; iv < _npoints; iv++ )
	{
		getRange(xmin, xmax, _px[iv]);
		getRange(ymin, ymax, _py[iv]);
		getRange(zmin, zmax, aZ[iv]);
	}

	xrange = xmax - xmin;
	yrange = ymax - ymin;
	zrange = zmax - zmin;
	aspect_ratio = xrange/yrange;
	_xscale = 1.0 / xrange;
	_yscale = 1.0 / yrange;
	 
	// handle case of a flat bed that doesn't necessarily pass through z=0
	_zscale = (zrange == 0.0) ? 1.0 : 1.0/zrange;

	_xoffset = xmin;
	_yoffset = ymin;
	_zoffset = zmin;
	if (!_bedslopeLoaded)
	{
		// Only set on first load; subsequent calls (e.g. bedslope texture change) must not
		// overwrite stageoffset/stageheightmax that the user has already adjusted.
		_state.stageoffset = (float)zmin;
		_state.stageheightmax = (zrange > 0.0f) ? zrange : 1.0f;
	}
	_bedslopeLoaded = true;
	_xcenter = 0.5;
	_ycenter = 0.5;
	_zcenter = 0.0;

	if( aspect_ratio > 1.0 )
	{
		_scale = 1.0/xrange;
		_ycenter /= aspect_ratio;
	}
	else
	{
		_scale = 1.0/yrange;
		_xcenter *= aspect_ratio;
	}

	osg::notify(osg::INFO) << "[SWWReader] xmin: " << xmin <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] xmax: " << xmax <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] xrange: " << xrange <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] xscale: " << _xscale <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] xcenter: " << _xcenter <<  std::endl;
	osg::notify(osg::INFO) <<  std::endl;

	osg::notify(osg::INFO) << "[SWWReader] ymin: " << ymin <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] ymax: " << ymax <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] yrange: " << yrange <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] yscale: " << _yscale <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] ycenter: " << _ycenter <<  std::endl;
	osg::notify(osg::INFO) <<  std::endl;

	osg::notify(osg::INFO) << "[SWWReader] zmin: " << zmin <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] zmax: " << zmax <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] zrange: " << zrange <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] zscale: " << _zscale <<  std::endl;
	osg::notify(osg::INFO) << "[SWWReader] zcenter: " << _zcenter <<  std::endl;
	osg::notify(osg::INFO) <<  std::endl;
}


float * SWWReader::loadBedslopeZ(unsigned int aTimestep)
{
	assert(_pz);

	// --- Check that the stage data hasn't shrunk
	size_t npoints = 0;
	_status.push_back( nc_inq_dimlen(_ncid, _npointsid, &npoints) );
	if (_statusHasError() || (npoints != _npoints))
	{
		// Our indices will not be out of bounds
		osg::notify(osg::FATAL) << "File changes have made it invalid! Please wait." <<  std::endl;
		return NULL;
	}

	if (!_elevationAnimated)
	{
		// Static bedslope, never changes
		_status.push_back( nc_get_var_float (_ncid, _zid, _pz) );
		return _pz;
	}

	size_t start[2], count[2];
	const ptrdiff_t stride[2] = {1,1};
	start[0] = aTimestep;
	start[1] = 0;
	count[0] = 1;
	count[1] = _npoints;

	// bedslope elevation from netcdf file
	_status.push_back(nc_get_vars_float (_ncid, _zid, start, count, stride, _pz));

	if (_statusHasError())
	{
		// Our indices will not be out of bounds
		osg::notify(osg::FATAL) << "Could not load variable bed elevation - check file format." <<  std::endl;
		return NULL;
	}

	return _pz;
}
