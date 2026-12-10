/*
  SWWReader

    A C++ class for reading ANUGA .sww files from within
    OpenSceneGraph.

    An SWW file is the visualization output of the ANUGA
    Shallow Water Wave equation solver. SWW files contain bedslope
    geometry and a sequence of stages at known timesteps.  The
    internal format is NetCDF. Use ncdump testfile.sww > out.txt to view.

    Authored under contract to Geoscience Australia by:

            Darran Edmundson
            ANU Supercomputer Facility Vizlab
            Australian National University
            Canberra, ACT 2600

    Copyright (C) 2004, 2009 Geoscience Australia
*/

#ifndef SWWREADER_H
#define SWWREADER_H

#include <string>
#include <project.h>
#include <iostream>
#include <osg/Geometry>

#include <filechangedcheck.h>


// needed to create a .lib file under win32/Visual Studio
#if defined(_MSC_VER)
    #define SWWREADER_EXPORT   __declspec(dllexport)
#else
    #define SWWREADER_EXPORT
#endif


typedef std::vector<unsigned int> triangle_list;

/**
 * Reader for an SWW file
 */
class SWWREADER_EXPORT SWWReader
{

public:

	/**
	 * Type of timeseries data represented by a 1D FloatArray
	 */
	enum TimeSeriesType
	{
		TSTYPE_MOMENTUM_MAGNITUDE = 0,	/**< Magnitude of momentum (m²/s) */
		TSTYPE_STAGE,					/**< Absolute water surface elevation (m) */
		TSTYPE_DEPTH,					/**< Water depth above bed (m) */
		TSTYPE_SPEED,					/**< Flow speed = momentum / depth (m/s) */
	};

	/** How stage/momentum data is sourced and coloured. */
	enum DataMode
	{
		DM_VERTEX          = 0,  /**< Per-vertex quantities (default) */
		DM_CENTROID_SMOOTH = 1,  /**< Centroid quantities expanded to vertices (smooth) */
		DM_CENTROID_FACETED = 2, /**< Centroid quantities, one flat colour per triangle */
		DM_NUM_OF          = 3
	};


    SWWReader(const std::string& filename);

    virtual bool isValid() {return _valid;}

	virtual bool isElevationAnimated() {	return _elevationAnimated;	}

    // bedslope
    virtual osg::ref_ptr<osg::Vec3Array> getBedslopeVertexArray() {return _bedslopevertices;}
    /** Estimated memory, in bytes, to open and display an SWW file, GPU buffers included;
     *  0 if the file cannot be read.  Reads only the header, so it is safe on any size. */
    static unsigned long long estimateLoadBytes(const std::string& filename);

    /** Memory the system can give us now, in bytes; 0 if this platform can't say. */
    static unsigned long long availableMemoryBytes();

    /** Extra memory, in bytes, that the faceted data mode needs on top of the others. */
    unsigned long long facetedExtraBytes() const;

    virtual osg::ref_ptr<osg::Vec3Array> getBedslopeNormalArray();
    virtual osg::ref_ptr<osg::DrawElementsUInt> getBedslopeIndexArray() {return _bedslopeindices;}
    virtual osg::ref_ptr<osg::Vec3Array> getBedslopeCentroidArray();
    virtual osg::ref_ptr<osg::Vec2Array> getBedslopeTextureCoords();

    virtual bool hasBedslopeTexture() {return (_state.bedslopetexturefilename != NULL);}
    virtual void setBedslopeTexture( std::string filename, const std::string& georefPath = "" );
    virtual osg::Image* getBedslopeTexture();

	/**
	 * Load the bedslope at the given timestep.
	 * Note that the bedslope may deform dynamically at each timestep (ie a dam burst),
	 * or it may remain static.
	 * @param aIndex Timestep to load
	 * @return true if no error
	 */
	virtual bool loadBedslopeVertexArray(unsigned int aIndex);

    // stage
    virtual bool loadStageVertexArray(unsigned int index);
	virtual osg::ref_ptr<osg::Vec3Array> getStageVertexArray() {	return _stagevertices;	}
    virtual osg::ref_ptr<osg::Vec3Array> getStageVertexNormalArray() {return _stagevertexnormals;}
    virtual osg::ref_ptr<osg::Vec4Array> getStageColorArray() {return _stagecolors;}

	/**
	 * Given a polygon index, return the stage/momentum timeseries data at that point.
	 */
	virtual bool getTimeSeries(unsigned int aPolyIndex, TimeSeriesType aPlotType, osg::ref_ptr<osg::FloatArray> aData);
	/**
	 * Get the actual simulation time when this timestep occurred.
	 * @return the time that this timestep occurred in seconds
	 */
	virtual float getTime(unsigned int index);
    virtual size_t getNumberOfVertices() {return _npoints;}
    virtual unsigned int getNumberOfTimesteps() {return _ntimesteps;}

    virtual float getAlphaMin() {return _state.alphamin;}
    virtual float getAlphaMax() {return _state.alphamax;}
    virtual float getHeightMin() {return _state.heightmin;}
    virtual float getHeightMax() {return _state.heightmax;}
    virtual float getCullAngle() {return _state.cullangle;}

    virtual void setAlphaMin( float value ) {_state.alphamin = value;}
    virtual void setAlphaMax( float value ) {_state.alphamax = value;}
    virtual void setHeightMin( float value ) {_state.heightmin = value;}
    virtual void setHeightMax( float value ) {_state.heightmax = value;}
    virtual float getWetDepth() {return _state.wetdepth;}
    virtual void  setWetDepth(float value) {_state.wetdepth = value;}

    virtual void setCullAngle( float value ) {_state.cullangle = value;}
    virtual void toggleCulling() {_state.culling = _state.culling ? false : true;}
    virtual bool getCulling() {return _state.culling;}
    virtual void setCulling(bool value) {_state.culling = value;}

    virtual ColorMode getColorMode() {return _state.colorMode;}
    virtual void setColorMode(ColorMode m) {_state.colorMode = m;}
    virtual float getSpeedMax() {return _state.speedmax;}
    virtual void setSpeedMax(float v) {_state.speedmax = v;}
    virtual float getMomentumMax() {return _state.momentummax;}
    virtual void setMomentumMax(float v) {_state.momentummax = v;}
    virtual float getStageOffset() {return _state.stageoffset;}
    virtual void setStageOffset(float v) {_state.stageoffset = v;}
    virtual float getStageHeightMax() {return _state.stageheightmax;}
    virtual void setStageHeightMax(float v) {_state.stageheightmax = v;}

    virtual bool hasMaxima() { return _pmaxdepth != NULL; }

    virtual bool hasCentroidData() { return _hasCentroidData; }
    virtual DataMode getDataMode() { return _dataMode; }
    virtual void setDataMode(DataMode dm) { _dataMode = dm; }
    virtual bool getCentroidMode() { return _dataMode != DM_VERTEX; }
    virtual void setCentroidMode(bool v) { _dataMode = v ? DM_CENTROID_SMOOTH : DM_VERTEX; }
    virtual osg::ref_ptr<osg::Vec4Array> getFacetedColorArray() { return _faceted_stagecolors; }

    virtual float getActualMaxDepth();
    virtual float getActualMaxSpeed();
    virtual float getActualMaxMomentum();

    /** One wet triangle's flow, for the velocity arrows and streamlines. */
    struct FlowSample
    {
        float x, y, z;   /**< centroid in model coordinates (z = water surface) */
        float u, v;      /**< depth-averaged velocity, m/s */
        float size;      /**< the triangle's size, sqrt(2 x area), model units */
        float tx[3], ty[3];   /**< its corners, model coordinates */
    };

    /**
     * The flow at the timestep loaded by the last loadStageVertexArray(), one
     * sample per triangle at least minDepth metres deep.  Reads the same data
     * the water surface is drawn from (centroid values in the centroid modes,
     * else the average of the three vertices).  Returns false when the file
     * holds no momentum.
     */
    virtual bool getFlowSamples(std::vector<FlowSample>& out, float minDepth);

    /**
     * Flow (m3/s) through a polyline at every stored timestep, computed the
     * way anuga_core's get_flow_through_cross_section() does: each triangle
     * the line crosses contributes (length of line inside it) x (momentum
     * averaged over its three vertices) . (right-hand unit normal of the
     * segment, (dy, -dx)).  So flow is positive when it crosses from the
     * line's left to its right, looking from the first point to the next.
     * Points are in model coordinates (z ignored).  aCrossed returns how many
     * triangles the line crosses.  Returns false when the file holds no
     * momentum or the line crosses no triangle.
     */
    virtual bool getFlowThroughLine(const std::vector<osg::Vec3>& aModelPts,
                                    osg::ref_ptr<osg::FloatArray> aQ, size_t& aCrossed);

    /**
     * Ground and water levels along a polyline (a cross section or long
     * section), for every stored timestep.  Each triangle the line crosses
     * gives two samples, where the line enters and leaves it, with values
     * interpolated linearly from the triangle's three vertices; where the line
     * leaves the mesh (a hole, or past its edge) a sample of NaN breaks it.
     */
    struct SectionProfile
    {
        std::vector<float> dist;     /**< metres along the line, per sample */
        std::vector<float> ground;   /**< bed level (m); per sample, or T x samples when the bed changes */
        std::vector<float> stage;    /**< water level (m), T x samples */
        size_t T;                    /**< timesteps */
        bool bedAnimated;            /**< ground holds a row per timestep */
        float length;                /**< length of the whole line, metres */
        float groundAt(size_t t, size_t i) const { return ground[bedAnimated ? t * dist.size() + i : i]; }
        float stageAt(size_t t, size_t i) const { return stage[t * dist.size() + i]; }
    };

    /**
     * Fill aOut for the polyline aModelPts (model coordinates, z ignored).
     * aCrossed returns how many triangles it crosses.  Returns false when it
     * crosses none.
     */
    virtual bool getSection(const std::vector<osg::Vec3>& aModelPts, SectionProfile& aOut, size_t& aCrossed);

    /** The file's own x/y (as stored in the .sww) to model coordinates. */
    osg::Vec3 fileXYToModel(double x, double y)
    {
        return osg::Vec3((float)((x - _xoffset) * _scale - _xcenter), (float)((y - _yoffset) * _scale - _ycenter), 0.0f);
    }

    /** A level in metres (stage or elevation) to model z, as the water surface is drawn. */
    float levelToModelZ(float aLevel)
    {
        return (aLevel - _zoffset) * _scale - _zcenter;
    }

    /** Model coordinates back to the file's own x/y (as stored in the .sww). */
    void modelToFileXY(const osg::Vec3& m, double& x, double& y)
    {
        x = (m.x() + _xcenter) / _scale + _xoffset;
        y = (m.y() + _ycenter) / _scale + _yoffset;
    }

    /** x/y extent of the whole mesh in model coordinates. */
    virtual void getModelXYBounds(float& xmin, float& xmax, float& ymin, float& ymax);

    /** Model units per metre (x, y and z share it). */
    virtual float getModelScale() { return _scale; }

    /**
     * A speed to size velocity arrows by that does not change from frame to
     * frame: the 95th percentile of the peak speed over the run (the ANUGA GUI's rule), so one
     * spike does not shrink every other arrow.  Falls back to the speed
     * colour scale's maximum when no peak speeds are available.
     */
    virtual float getFlowReferenceSpeed();

    /**
     * Scan a sample of timesteps to find the min/max stage over wet cells.
     * Used to auto-set the CM_STAGE colour range at startup.
     * Falls back to the current stageoffset/stageheightmax on failure.
     */
    virtual void getWetStageRange(float& outMin, float& outMax);

    virtual void setVScale(float v) { _vscale = v; }
    
    virtual triangle_list getConnectivity(unsigned int index)
    {
        return triangle_list(_connectivityTriangles.begin() + _connectivityOffsets.at(index),
                             _connectivityTriangles.begin() + _connectivityOffsets.at(index + 1));
    }

    const std::string getSwollenDir() {return *(_state.swollendirectory);}
    virtual void setSwollenDir(const std::string path) {_state.swollendirectory = new std::string(path);}

    const std::string getSWWFilename() {return *(_state.swwfilename);}

    // Geographic info from SWW global attributes (zone = -1 if not present)
    int  getUTMZone() const { return _zone; }
    bool isSouthernHemisphere() const { return _south; }
    void setUTMZone(int zone) { _zone = zone; }
    void setSouthernHemisphere(bool south) { _south = south; }

    // EPSG code declared by the SWW file, or 0 if it carries none.  Note this is
    // what the file said, not necessarily what the zone above resolves to: an
    // unrecognised code is still reported here while leaving the zone unset.
    int  getEPSG() const { return _epsg; }

    // Map an EPSG code to a UTM zone and hemisphere.  Returns false if the code
    // is not one of the transverse-Mercator grids we can georeference from; on
    // success crsName points to a static human-readable name for the CRS family.
    static bool epsgToUTM(int epsg, int& zone, bool& south, const char*& crsName);
    void getTerrainBoundsUTM(double& xmin, double& xmax, double& ymin, double& ymax) const;

	virtual bool refresh();


protected:

    virtual ~SWWReader();

	/**
	 * Free all resources associated with this loaded file.
	 */
	void clear();

	/**
	 * Pre-compute per-vertex maxima over all timesteps.
	 * Populates _pmaxdepth, _pmaxspeed, _pmaxmomentum, _pmaxstage.
	 */
	void computeMaxima();

	/**
	 * Try to load precomputed centroid maxima (max_stage_c, max_depth_c,
	 * max_speed_c, max_uh_c) from the SWW file.  If all four variables are
	 * present, expands them to per-vertex arrays via centroid averaging and
	 * returns true, skipping the full timestep scan in computeMaxima().
	 * Returns false if any variable is missing (caller should fall back to
	 * computeMaxima()).
	 */
	bool tryLoadCentroidMaxima();

	/**
	 * Reload all the data from this file.
	 */
	bool load();

	/**
	 * Get the bounding volume of the bedslope mesh.
	 * @param aZData pointer to z data for the bedslope mesh.
	 */
	void getBedslopeBoundingVolume(const float * aZData);

private:
	/**
	 * Access the bedslope heights.
	 * sww file must be open or method will fail
	 * @param aTimestep timestep index
	 * @return pointer to bedslope height data
	 */
	float * loadBedslopeZ(unsigned int aTimestep);

protected:

    // state contains all the info needed to serialize
    struct
    {
          float alphamax;  // define alpha (transparency) function
          float alphamin;
          float heightmax;
          float heightmin;
          float wetdepth;  // depth (m) at which water reaches full opacity; 0 = use alphamin/alphamax ramp

          float cullangle;  // cull triangles with steepness angle above this value
          bool culling;   // culling is on or off

          ColorMode colorMode;
          float speedmax;      // m/s at which speed colormap saturates to red
          float momentummax;   // m²/s at which momentum colormap saturates to red
          float stageoffset;     // stage (m) at which colour scale starts (default: domain zmin)
          float stageheightmax;  // stage colour span (m); auto-set to terrain z-range

          std::string* swwfilename;
          std::string* bedslopetexturefilename;
          std::string* swollendirectory;

    } _state;


    // constructor determines SWW validity (netcdf + proper structure)
    bool _valid;

    // netCDF file id
    int _ncid;

    // netcdf dimension ids
    int _nvolumesid, _nverticesid, _npointsid, _ntimestepsid;

    // netcdf dimension values
    size_t _nvolumes, _nvertices, _npoints, _ntimesteps;

    // netcdf variable ids
    int _xid, _yid, _zid, _volumesid, _timeid, _stageid, _xmomentumid, _ymomentumid;

    // netcdf variable values (allocated in constructor)
    float *_px, *_py, *_pz, *_ptime, *_pstage, *_pxmomentum, *_pymomentum;
    unsigned int *_pvolumes;

    // per-vertex maxima over all timesteps (computed once at load)
    float *_pmaxdepth;      /**< max(stage - bed, 0) */
    float *_pmaxstage;      /**< max absolute stage */
    float _flowRefSpeed;    /**< cached getFlowReferenceSpeed(), <0 until computed */

    /** Where a polyline crosses a triangle: segment k, line parameter tlo..thi on it. */
    struct LineSpan { unsigned int tri; size_t seg; double tlo, thi; };
    /** Every triangle a polyline (in the file's own x/y) crosses, in triangle order. */
    void lineSpans(const std::vector<double>& xs, const std::vector<double>& ys, std::vector<LineSpan>& out);
    /** The time series of a per-vertex variable at the given vertices: out[n*T + t]. */
    bool readNodeSeries(int varid, const std::vector<unsigned int>& nodes, std::vector<float>& out);
    float *_pmaxspeed;      /**< max speed = |momentum|/depth, wet cells only */
    float *_pmaxmomentum;   /**< max momentum magnitude */

    // fixed geometry - this is the land and other objects which are static
    osg::ref_ptr<osg::DrawElementsUInt> _bedslopeindices;
    osg::ref_ptr<osg::Vec2Array> _bedslopetexcoords;

	// land geometry that can change per timestep
    osg::ref_ptr<osg::Vec3Array> _bedslopevertices;
    osg::ref_ptr<osg::Vec3Array> _bedslopenormals;
	osg::ref_ptr<osg::Vec3Array> _bedslopecentroids;

    // water geometry that changes per timestep
    osg::ref_ptr<osg::Vec3Array> _stagevertices;
    osg::ref_ptr<osg::Vec3Array> _stageprimitivenormals;
    osg::ref_ptr<osg::Vec3Array> _stagevertexnormals;
    osg::ref_ptr<osg::Vec4Array> _stagecolors;

    // optional geodata for bedslope texture map
    struct
    {
        bool hasData;
        int xresolution, yresolution;
        float xorigin, yorigin;
        float xpixel, ypixel;
        float rotation;
    } _bedslopegeodata;


	// bedslope vertex scale and shift factors (for normalizing to unit cube)
	float _xscale, _yscale, _zscale, _scale;
	float _xoffset, _yoffset, _zoffset;
	float _xcenter, _ycenter, _zcenter;

	float _vscale;	/**< Viewer vertical exaggeration factor; used to correct normals */
	
	// sww file can contain optional global offset attributes
	float _xllcorner, _yllcorner;

	// UTM zone and hemisphere (zone = -1 if absent or invalid)
	int  _zone;
	bool _south;

	// EPSG code as declared by the file (0 if absent)
	int  _epsg;
	
	// stack of return values from netcdf function calls
	std::vector<int> _status;

	bool _elevationAnimated;	/**< True if the elevation data is animated */
	bool _bedslopeLoaded;		/**< True after first bedslope load; prevents stageoffset reset on texture-mode switches */

	// Centroid (triangle-centre) quantities — present only in some SWW files.
	// When _dataMode != DM_VERTEX, loadStageVertexArray reads these instead of
	// the vertex quantities and expands them to per-vertex via connectivity averaging.
	bool      _hasCentroidData;
	DataMode  _dataMode;
	osg::ref_ptr<osg::Vec4Array> _faceted_stagecolors;  /**< per-triangle colors for DM_CENTROID_FACETED */
	int   _stageid_c, _xmomentumid_c, _ymomentumid_c, _zid_c;
	float *_pstage_c;       /**< centroid stage buffer [nvolumes], one timestep */
	float *_pxmomentum_c;   /**< centroid xmomentum buffer [nvolumes] */
	float *_pymomentum_c;   /**< centroid ymomentum buffer [nvolumes] */
	float *_pz_c;           /**< centroid elevation [nvolumes], static */
	float *_pstage_v;       /**< centroid stage expanded to vertices [npoints] */
	float *_pxmomentum_v;
	float *_pymomentum_v;
	float *_pz_cv;          /**< centroid elevation expanded to vertices, or NULL */

	/**
	 * Expand a per-centroid array [nvolumes] to per-vertex [npoints] by
	 * averaging the values of all triangles sharing each vertex.
	 */
	void expandCentroidsToVertices(const float* src, float* dst);

	// error checker (iterates through _status stack)
	bool _statusHasError();
	
	// triangle connectivity, list (indexed by vertex number) of 
	// lists (indices of triangles sharing this vertex)
	// Triangles sharing each vertex, in compressed sparse row form: those of vertex iv
	// are _connectivityTriangles[_connectivityOffsets[iv] .. _connectivityOffsets[iv+1]).
	// One vector per vertex costs about 3x as much on a large mesh.
	std::vector<size_t> _connectivityOffsets;
	std::vector<unsigned int> _connectivityTriangles;

	// Built on request: per-triangle bedslope normals and centroids, 24 bytes a triangle.
	void computeBedslopePrimitiveArrays();
	
	FileChangedCheck _fileChanged;	/**< Monitor this file for disk changes. */
};

#endif  // SWWREADER_H
