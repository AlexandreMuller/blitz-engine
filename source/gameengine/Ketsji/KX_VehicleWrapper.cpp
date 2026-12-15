/*
 * ***** BEGIN GPL LICENSE BLOCK *****
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 * ***** END GPL LICENSE BLOCK *****
 */

/** \file gameengine/Ketsji/KX_VehicleWrapper.cpp
 *  \ingroup ketsji
 */

#include "KX_VehicleWrapper.h"

#include <algorithm>
#include <cstring>
#include "KX_GameObject.h"
#include "KX_Globals.h"
#include "KX_MotionState.h"
#include "KX_PyMath.h"
#include "PHY_IVehicle.h"

using namespace blender;

KX_VehicleWrapper::KX_VehicleWrapper(PHY_IVehicle *vehicle) : m_vehicle(vehicle)
{
}

KX_VehicleWrapper::~KX_VehicleWrapper()
{
}

std::string KX_VehicleWrapper::GetName()
{
  return "KX_VehicleWrapper";
}

#ifdef WITH_PYTHON

static bool raise_exc_wheel(PHY_IVehicle *vehicle, int i, const char *method)
{
  if (i < 0 || i >= vehicle->GetNumWheels()) {
    PyErr_Format(PyExc_ValueError,
                 "%s(...): wheel index %d out of range (0 to %d).",
                 method,
                 i,
                 vehicle->GetNumWheels() - 1);
    return true;
  }
  else {
    return false;
  }
}

#  define WHEEL_INDEX_CHECK_OR_RETURN(i, method) \
    if (raise_exc_wheel(m_vehicle, i, method)) { \
      return nullptr; \
    } \
    (void)0

PyObject *KX_VehicleWrapper::PyAddWheel(PyObject *args)
{

  PyObject *pylistPos, *pylistDir, *pylistAxleDir;
  PyObject *wheelGameObject;
  float suspensionRestLength, wheelRadius;
  int hasSteering;

  if (PyArg_ParseTuple(args,
                       "OOOOffi:addWheel",
                       &wheelGameObject,
                       &pylistPos,
                       &pylistDir,
                       &pylistAxleDir,
                       &suspensionRestLength,
                       &wheelRadius,
                       &hasSteering)) {
    KX_GameObject *gameOb;
    if (!ConvertPythonToGameObject(KX_GetActiveScene()->GetLogicManager(),
                                   wheelGameObject,
                                   &gameOb,
                                   false,
                                   "vehicle.addWheel(...): KX_VehicleWrapper (first argument)"))
      return nullptr;

    if (gameOb->GetSGNode()) {
      MT_Vector3 attachPos, attachDir, attachAxle;
      if (!PyVecTo(pylistPos, attachPos)) {
        PyErr_SetString(
            PyExc_AttributeError,
            "addWheel(...) Unable to add wheel. attachPos must be a vector with 3 elements.");
        return nullptr;
      }
      if (!PyVecTo(pylistDir, attachDir)) {
        PyErr_SetString(
            PyExc_AttributeError,
            "addWheel(...) Unable to add wheel. downDir must be a vector with 3 elements.");
        return nullptr;
      }
      if (!PyVecTo(pylistAxleDir, attachAxle)) {
        PyErr_SetString(
            PyExc_AttributeError,
            "addWheel(...) Unable to add wheel. axleDir must be a vector with 3 elements.");
        return nullptr;
      }

      // someone reverse some conventions inside Bullet (axle winding)
      attachAxle = -attachAxle;

      if (wheelRadius <= 0) {
        PyErr_SetString(PyExc_AttributeError,
                        "addWheel(...) Unable to add wheel. wheelRadius must be positive.");
        return nullptr;
      }

      PHY_IMotionState *motionState = new KX_MotionState(gameOb->GetSGNode());
      m_vehicle->AddWheel(motionState,
                          attachPos,
                          attachDir,
                          attachAxle,
                          suspensionRestLength,
                          wheelRadius,
                          hasSteering);
    }
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PyGetWheelPosition(PyObject *args)
{

  int wheelIndex;

  if (PyArg_ParseTuple(args, "i:getWheelPosition", &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "getWheelPosition");

    return PyObjectFrom(m_vehicle->GetWheelPosition(wheelIndex));
  }
  return nullptr;
}

PyObject *KX_VehicleWrapper::PyGetWheelRotation(PyObject *args)
{
  int wheelIndex;
  if (PyArg_ParseTuple(args, "i:getWheelRotation", &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "getWheelRotation");

    return PyFloat_FromDouble(m_vehicle->GetWheelRotation(wheelIndex));
  }
  return nullptr;
}

PyObject *KX_VehicleWrapper::PyGetWheelOrientationQuaternion(PyObject *args)
{
  int wheelIndex;
  if (PyArg_ParseTuple(args, "i:getWheelOrientationQuaternion", &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "getWheelOrientationQuaternion");

    const MT_Quaternion quat = m_vehicle->GetWheelOrientationQuaternion(wheelIndex);
    const MT_Matrix3x3 ornmat(quat);
    return PyObjectFrom(ornmat);
  }
  return nullptr;
}

PyObject *KX_VehicleWrapper::PyGetNumWheels(PyObject *args)
{
  return PyLong_FromLong(m_vehicle->GetNumWheels());
}

PyObject *KX_VehicleWrapper::PyGetConstraintId(PyObject *args)
{
  return PyLong_FromLong(m_vehicle->GetUserConstraintId());
}

PyObject *KX_VehicleWrapper::PyApplyEngineForce(PyObject *args)
{
  float force;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:applyEngineForce", &force, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "applyEngineForce");

    //force *= -1.f;  // someone reverse some conventions inside Bullet (axle winding)
    m_vehicle->ApplyEngineForce(force, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetTyreFriction(PyObject *args)
{
  float wheelFriction;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:setTyreFriction", &wheelFriction, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "setTyreFriction");

    m_vehicle->SetWheelFriction(wheelFriction, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetSuspensionStiffness(PyObject *args)
{
  float suspensionStiffness;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:setSuspensionStiffness", &suspensionStiffness, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "setSuspensionStiffness");

    m_vehicle->SetSuspensionStiffness(suspensionStiffness, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetSuspensionDamping(PyObject *args)
{
  float suspensionDamping;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:setSuspensionDamping", &suspensionDamping, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "setSuspensionDamping");

    m_vehicle->SetSuspensionDamping(suspensionDamping, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetSuspensionCompression(PyObject *args)
{
  float suspensionCompression;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:setSuspensionCompression", &suspensionCompression, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "setSuspensionCompression");

    m_vehicle->SetSuspensionCompression(suspensionCompression, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetRollInfluence(PyObject *args)
{
  float rollInfluence;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:setRollInfluence", &rollInfluence, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "setRollInfluence");

    m_vehicle->SetRollInfluence(rollInfluence, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PyApplyBraking(PyObject *args)
{
  float braking;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:applyBraking", &braking, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "applyBraking");

    m_vehicle->ApplyBraking(braking, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetSteeringValue(PyObject *args)
{
  float steeringValue;
  int wheelIndex;

  if (PyArg_ParseTuple(args, "fi:setSteeringValue", &steeringValue, &wheelIndex)) {
    WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "setSteeringValue");

    m_vehicle->SetSteeringValue(steeringValue, wheelIndex);
  }
  else {
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PyGetConstraintType(PyObject *args)
{
  return PyLong_FromLong(m_vehicle->GetUserConstraintType());
}

static PyObject *raise_legacy_unsupported(const char *method)
{
  PyErr_Format(PyExc_NotImplementedError,
               "%s(...): only available on vehicles created with model='fundamentals' "
               "(bge.constraints.createVehicle(chassis, model='fundamentals')).",
               method);
  return nullptr;
}

PyObject *KX_VehicleWrapper::PySetInput(PyObject *args)
{
  BlitzVehicleInput input;

  if (!PyArg_ParseTuple(args,
                        "ff|fff:setInput",
                        &input.throttle,
                        &input.steer,
                        &input.brake,
                        &input.handbrake,
                        &input.burnout)) {
    return nullptr;
  }

  /* Plan 4.7: throttle/steer -1..1, brake/handbrake/burnout 0..1. */
  input.throttle = std::min(1.0f, std::max(-1.0f, input.throttle));
  input.steer = std::min(1.0f, std::max(-1.0f, input.steer));
  input.brake = std::min(1.0f, std::max(0.0f, input.brake));
  input.handbrake = std::min(1.0f, std::max(0.0f, input.handbrake));
  input.burnout = std::min(1.0f, std::max(0.0f, input.burnout));

  if (!m_vehicle->SetInput(input)) {
    return raise_legacy_unsupported("setInput");
  }
  Py_RETURN_NONE;
}

static bool kw_float(PyObject *obj, float *out, const char *name)
{
  if (!obj) {
    return false;
  }
  const double value = PyFloat_AsDouble(obj);
  if (value == -1.0 && PyErr_Occurred()) {
    PyErr_Format(PyExc_TypeError, "%s must be a number.", name);
    throw name;
  }
  *out = float(value);
  return true;
}

static bool parse_tire_preset(const char *name, BlitzTirePreset *preset)
{
  static const struct {
    const char *name;
    BlitzTirePreset preset;
  } presets[] = {{"eco", BLITZ_TIRE_ECO},
                 {"touring", BLITZ_TIRE_TOURING},
                 {"sport", BLITZ_TIRE_SPORT},
                 {"uhp", BLITZ_TIRE_UHP},
                 {"semi_slick", BLITZ_TIRE_SEMI_SLICK},
                 {"truck", BLITZ_TIRE_TRUCK}};
  for (const auto &entry : presets) {
    if (strcmp(entry.name, name) == 0) {
      *preset = entry.preset;
      return true;
    }
  }
  PyErr_Format(PyExc_ValueError,
               "tirePreset must be one of 'eco', 'touring', 'sport', 'uhp', 'semi_slick', "
               "'truck', not '%s'.",
               name);
  return false;
}

PyObject *KX_VehicleWrapper::PySetWheelConfig(PyObject *args, PyObject *kwds)
{
  int wheelIndex;
  PyObject *width = nullptr, *mass = nullptr, *rayCount = nullptr, *raySpread = nullptr;
  PyObject *travel = nullptr, *springRate = nullptr, *damperRate = nullptr;
  PyObject *gripLong = nullptr, *gripLat = nullptr, *rolling = nullptr;
  PyObject *peakRatio = nullptr, *peakAngle = nullptr, *relaxLong = nullptr, *relaxLat = nullptr;
  const char *presetName = nullptr;
  static const char *kwlist[] = {"wheel",
                                 "width",
                                 "mass",
                                 "rayCount",
                                 "raySpread",
                                 "travel",
                                 "springRate",
                                 "damperRate",
                                 "tirePreset",
                                 "gripLongitudinal",
                                 "gripLateral",
                                 "rollingResistance",
                                 "peakSlipRatio",
                                 "peakSlipAngle",
                                 "relaxLongitudinal",
                                 "relaxLateral",
                                 nullptr};

  if (!PyArg_ParseTupleAndKeywords(args,
                                   kwds,
                                   "i|$OOOOOOOzOOOOOOO:setWheelConfig",
                                   const_cast<char **>(kwlist),
                                   &wheelIndex,
                                   &width,
                                   &mass,
                                   &rayCount,
                                   &raySpread,
                                   &travel,
                                   &springRate,
                                   &damperRate,
                                   &presetName,
                                   &gripLong,
                                   &gripLat,
                                   &rolling,
                                   &peakRatio,
                                   &peakAngle,
                                   &relaxLong,
                                   &relaxLat)) {
    return nullptr;
  }

  const int numWheels = m_vehicle->GetNumWheels();
  if (wheelIndex != -1 && (wheelIndex < 0 || wheelIndex >= numWheels)) {
    PyErr_Format(PyExc_ValueError,
                 "setWheelConfig(...): wheel index %d out of range (-1 for all, or 0 to %d).",
                 wheelIndex,
                 numWheels - 1);
    return nullptr;
  }

  BlitzTirePreset preset = BLITZ_TIRE_SPORT;
  if (presetName && !parse_tire_preset(presetName, &preset)) {
    return nullptr;
  }

  const int first = wheelIndex == -1 ? 0 : wheelIndex;
  const int last = wheelIndex == -1 ? numWheels - 1 : wheelIndex;
  try {
    for (int i = first; i <= last; i++) {
      BlitzWheelConfig config;
      if (!m_vehicle->GetWheelConfig(i, config)) {
        return raise_legacy_unsupported("setWheelConfig");
      }
      if (presetName) {
        config.tire = BlitzTireConfigFromPreset(preset);
      }
      float v;
      if (kw_float(width, &v, "width")) config.width = v;
      if (kw_float(mass, &v, "mass")) config.mass = v;
      if (kw_float(raySpread, &v, "raySpread")) config.raySpread = v;
      if (kw_float(travel, &v, "travel")) config.suspension.travel = v;
      if (kw_float(springRate, &v, "springRate")) config.suspension.stiffness = v;
      if (kw_float(damperRate, &v, "damperRate")) config.suspension.damping = v;
      if (kw_float(rolling, &v, "rollingResistance")) config.tire.rollingResistance = v;
      if (kw_float(peakRatio, &v, "peakSlipRatio")) config.tire.peakSlipRatio = v;
      if (kw_float(peakAngle, &v, "peakSlipAngle")) config.tire.peakSlipAngleDeg = v;
      if (kw_float(relaxLong, &v, "relaxLongitudinal")) config.tire.longitudinalRelaxation = v;
      if (kw_float(relaxLat, &v, "relaxLateral")) config.tire.lateralRelaxation = v;
      float gl = config.tire.longitudinalGrip, gt = config.tire.lateralGrip;
      const bool setLong = kw_float(gripLong, &gl, "gripLongitudinal");
      const bool setLat = kw_float(gripLat, &gt, "gripLateral");
      if (setLong || setLat) {
        BlitzTireScaleGrip(config.tire, gl, gt);
      }
      if (rayCount) {
        const long count = PyLong_AsLong(rayCount);
        if (count == -1 && PyErr_Occurred()) {
          PyErr_SetString(PyExc_TypeError, "rayCount must be an int.");
          return nullptr;
        }
        if (count < 1 || count > BLITZ_VEHICLE_MAX_RAYS) {
          PyErr_Format(PyExc_ValueError, "rayCount must be 1 to %d.", BLITZ_VEHICLE_MAX_RAYS);
          return nullptr;
        }
        config.rayCount = int(count);
      }
      m_vehicle->SetWheelConfig(i, config);
    }
  }
  catch (const char *) {
    return nullptr;  // the TypeError is already set
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetVehicleConfig(PyObject *args, PyObject *kwds)
{
  PyObject *maxBrake = nullptr, *maxHandbrake = nullptr, *speedLimit = nullptr, *dragArea = nullptr;
  static const char *kwlist[] =
      {"maxBrakeTorque", "maxHandbrakeTorque", "speedLimit", "dragArea", nullptr};

  if (!PyArg_ParseTupleAndKeywords(args,
                                   kwds,
                                   "|$OOOO:setVehicleConfig",
                                   const_cast<char **>(kwlist),
                                   &maxBrake,
                                   &maxHandbrake,
                                   &speedLimit,
                                   &dragArea)) {
    return nullptr;
  }

  BlitzVehicleConfig config;
  if (!m_vehicle->GetVehicleConfig(config)) {
    return raise_legacy_unsupported("setVehicleConfig");
  }
  try {
    float v;
    if (kw_float(maxBrake, &v, "maxBrakeTorque")) config.maxBrakeTorque = v;
    if (kw_float(maxHandbrake, &v, "maxHandbrakeTorque")) config.maxHandbrakeTorque = v;
    if (kw_float(speedLimit, &v, "speedLimit")) config.speedLimit = v;
    if (kw_float(dragArea, &v, "dragArea")) config.dragArea = v;
  }
  catch (const char *) {
    return nullptr;
  }
  m_vehicle->SetVehicleConfig(config);
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PySetAntiRoll(PyObject *args)
{
  int wheelA, wheelB;
  float rate;
  if (!PyArg_ParseTuple(args, "iif:setAntiRoll", &wheelA, &wheelB, &rate)) {
    return nullptr;
  }
  WHEEL_INDEX_CHECK_OR_RETURN(wheelA, "setAntiRoll");
  WHEEL_INDEX_CHECK_OR_RETURN(wheelB, "setAntiRoll");
  if (!m_vehicle->SetAntiRoll(wheelA, wheelB, rate)) {
    if (m_vehicle->GetModel() != PHY_VEHICLE_MODEL_FUNDAMENTALS) {
      return raise_legacy_unsupported("setAntiRoll");
    }
    PyErr_SetString(PyExc_ValueError, "setAntiRoll(...): the two wheels must be different.");
    return nullptr;
  }
  Py_RETURN_NONE;
}

PyObject *KX_VehicleWrapper::PyGetVehicleState(PyObject *args)
{
  BlitzVehicleState state;
  if (!m_vehicle->GetVehicleState(state)) {
    return raise_legacy_unsupported("getVehicleState");
  }

  return Py_BuildValue("{s:f,s:f,s:f,s:i,s:f,s:f,s:i,s:i,s:i,s:f}",
                       "speed",
                       state.speed,
                       "slideAngle",
                       state.slideAngleDeg,
                       "rpm",
                       state.rpm,
                       "gear",
                       state.gear,
                       "driftIntent",
                       state.driftIntent,
                       "driftControl",
                       state.driftControl,
                       "groundedWheels",
                       state.groundedWheels,
                       "raycasts",
                       state.raycastsLastStep,
                       "steps",
                       state.stepCount,
                       "dt",
                       state.lastDt);
}

PyObject *KX_VehicleWrapper::PyGetWheelState(PyObject *args)
{
  int wheelIndex;
  if (!PyArg_ParseTuple(args, "i:getWheelState", &wheelIndex)) {
    return nullptr;
  }
  WHEEL_INDEX_CHECK_OR_RETURN(wheelIndex, "getWheelState");

  BlitzWheelState state;
  if (!m_vehicle->GetWheelState(wheelIndex, state)) {
    return raise_legacy_unsupported("getWheelState");
  }

  PyObject *dict = Py_BuildValue(
      "{s:O,s:O,s:O,s:i,s:f,s:f,s:f,s:f,s:f,s:f,s:f,s:f,s:i}",
      "grounded",
      state.grounded ? Py_True : Py_False,
      "locked",
      state.locked ? Py_True : Py_False,
      "absActive",
      state.absActive ? Py_True : Py_False,
      "tireState",
      state.tireState,
      "load",
      state.load,
      "slipRatio",
      state.slipRatio,
      "slipAngle",
      state.slipAngle,
      "spin",
      state.spin,
      "suspensionLength",
      state.suspensionLength,
      "driveTorque",
      state.driveTorque,
      "brakeTorque",
      state.brakeTorque,
      "compression",
      state.compression,
      "raysHit",
      state.raysHit);
  if (!dict) {
    return nullptr;
  }

  PyObject *point = PyObjectFrom(
      MT_Vector3(state.contactPoint[0], state.contactPoint[1], state.contactPoint[2]));
  PyObject *normal = PyObjectFrom(
      MT_Vector3(state.contactNormal[0], state.contactNormal[1], state.contactNormal[2]));
  PyDict_SetItemString(dict, "contactPoint", point);
  PyDict_SetItemString(dict, "contactNormal", normal);
  Py_XDECREF(point);
  Py_XDECREF(normal);
  return dict;
}

PyObject *KX_VehicleWrapper::pyattr_get_model(EXP_PyObjectPlus *self_v,
                                              const EXP_PYATTRIBUTE_DEF *attrdef)
{
  KX_VehicleWrapper *self = static_cast<KX_VehicleWrapper *>(self_v);
  return PyUnicode_FromString(self->m_vehicle->GetModel() == PHY_VEHICLE_MODEL_FUNDAMENTALS ?
                                  "fundamentals" :
                                  "legacy");
}

// python specific stuff
PyTypeObject KX_VehicleWrapper::Type = {PyVarObject_HEAD_INIT(nullptr, 0) "KX_VehicleWrapper",
                                        sizeof(EXP_PyObjectPlus_Proxy),
                                        0,
                                        py_base_dealloc,
                                        0,
                                        0,
                                        0,
                                        0,
                                        py_base_repr,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        Methods,
                                        0,
                                        0,
                                        &EXP_PyObjectPlus::Type,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        py_base_new};

PyMethodDef KX_VehicleWrapper::Methods[] = {
    {"addWheel", (PyCFunction)KX_VehicleWrapper::sPyAddWheel, METH_VARARGS},
    {"getNumWheels", (PyCFunction)KX_VehicleWrapper::sPyGetNumWheels, METH_VARARGS},
    {"getWheelOrientationQuaternion",
     (PyCFunction)KX_VehicleWrapper::sPyGetWheelOrientationQuaternion,
     METH_VARARGS},
    {"getWheelRotation", (PyCFunction)KX_VehicleWrapper::sPyGetWheelRotation, METH_VARARGS},
    {"getWheelPosition", (PyCFunction)KX_VehicleWrapper::sPyGetWheelPosition, METH_VARARGS},
    {"getConstraintId", (PyCFunction)KX_VehicleWrapper::sPyGetConstraintId, METH_VARARGS},
    {"getConstraintType", (PyCFunction)KX_VehicleWrapper::sPyGetConstraintType, METH_VARARGS},
    {"setSteeringValue", (PyCFunction)KX_VehicleWrapper::sPySetSteeringValue, METH_VARARGS},
    {"applyEngineForce", (PyCFunction)KX_VehicleWrapper::sPyApplyEngineForce, METH_VARARGS},
    {"applyBraking", (PyCFunction)KX_VehicleWrapper::sPyApplyBraking, METH_VARARGS},
    {"setTyreFriction", (PyCFunction)KX_VehicleWrapper::sPySetTyreFriction, METH_VARARGS},
    {"setSuspensionStiffness",
     (PyCFunction)KX_VehicleWrapper::sPySetSuspensionStiffness,
     METH_VARARGS},
    {"setSuspensionDamping",
     (PyCFunction)KX_VehicleWrapper::sPySetSuspensionDamping,
     METH_VARARGS},
    {"setSuspensionCompression",
     (PyCFunction)KX_VehicleWrapper::sPySetSuspensionCompression,
     METH_VARARGS},
    {"setRollInfluence", (PyCFunction)KX_VehicleWrapper::sPySetRollInfluence, METH_VARARGS},
    {"setInput", (PyCFunction)KX_VehicleWrapper::sPySetInput, METH_VARARGS},
    {"setWheelConfig",
     (PyCFunction)KX_VehicleWrapper::sPySetWheelConfig,
     METH_VARARGS | METH_KEYWORDS},
    {"setVehicleConfig",
     (PyCFunction)KX_VehicleWrapper::sPySetVehicleConfig,
     METH_VARARGS | METH_KEYWORDS},
    {"setAntiRoll", (PyCFunction)KX_VehicleWrapper::sPySetAntiRoll, METH_VARARGS},
    {"getVehicleState", (PyCFunction)KX_VehicleWrapper::sPyGetVehicleState, METH_VARARGS},
    {"getWheelState", (PyCFunction)KX_VehicleWrapper::sPyGetWheelState, METH_VARARGS},
    {nullptr, nullptr}  // Sentinel
};

PyAttributeDef KX_VehicleWrapper::Attributes[] = {
    EXP_PYATTRIBUTE_RW_FUNCTION(
        "rayMask", KX_VehicleWrapper, pyattr_get_ray_mask, pyattr_set_ray_mask),
    EXP_PYATTRIBUTE_RO_FUNCTION("constraint_id", KX_VehicleWrapper, pyattr_get_constraintId),
    EXP_PYATTRIBUTE_RO_FUNCTION("constraint_type", KX_VehicleWrapper, pyattr_get_constraintType),
    EXP_PYATTRIBUTE_RO_FUNCTION("model", KX_VehicleWrapper, pyattr_get_model),
    EXP_PYATTRIBUTE_NULL  // Sentinel
};

PyObject *KX_VehicleWrapper::pyattr_get_constraintId(EXP_PyObjectPlus *self_v,
                                                     const EXP_PYATTRIBUTE_DEF *attrdef)
{
  KX_VehicleWrapper *self = static_cast<KX_VehicleWrapper *>(self_v);
  return PyLong_FromLong(self->m_vehicle->GetUserConstraintId());
}

PyObject *KX_VehicleWrapper::pyattr_get_constraintType(EXP_PyObjectPlus *self_v,
                                                       const EXP_PYATTRIBUTE_DEF *attrdef)
{
  return PyLong_FromLong(PHY_VEHICLE_CONSTRAINT);
}

PyObject *KX_VehicleWrapper::pyattr_get_ray_mask(EXP_PyObjectPlus *self,
                                                 const struct EXP_PYATTRIBUTE_DEF *attrdef)
{
  KX_VehicleWrapper *wrapper = static_cast<KX_VehicleWrapper *>(self);
  return PyLong_FromLong(wrapper->m_vehicle->GetRayCastMask());
}

int KX_VehicleWrapper::pyattr_set_ray_mask(EXP_PyObjectPlus *self,
                                           const struct EXP_PYATTRIBUTE_DEF *attrdef,
                                           PyObject *value)
{
  KX_VehicleWrapper *wrapper = static_cast<KX_VehicleWrapper *>(self);

  int mask = PyLong_AsLong(value);

  if (mask == -1 && PyErr_Occurred()) {
    PyErr_SetString(PyExc_TypeError,
                    "rayMask = int: KX_VehicleWrapper, expected an int bit field");
    return PY_SET_ATTR_FAIL;
  }

  if (mask == 0 || mask & ~((1 << OB_MAX_COL_MASKS) - 1)) {
    PyErr_Format(PyExc_AttributeError,
                 "rayMask = int: KX_VehicleWrapper, expected a int bit field, 0 < rayMask < %i",
                 (1 << OB_MAX_COL_MASKS));
    return PY_SET_ATTR_FAIL;
  }

  wrapper->m_vehicle->SetRayCastMask(mask);

  return PY_SET_ATTR_SUCCESS;
}

#endif  // WITH_PYTHON
