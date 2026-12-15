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
 * The Original Code is Copyright (C) 2001-2002 by NaN Holding BV.
 * All rights reserved.
 *
 * The Original Code is: all of this file.
 *
 * Contributor(s): none yet.
 *
 * ***** END GPL LICENSE BLOCK *****
 */

/** \file gameengine/Rasterizer/RAS_BucketManager.cpp
 *  \ingroup bgerast
 */

#ifdef _MSC_VER
/* don't show these anoying STL warnings */
#  pragma warning(disable : 4786)
#endif

#include "RAS_BucketManager.h"

#include "RAS_IPolygonMaterial.h"

using namespace blender;

RAS_BucketManager::RAS_BucketManager()
{
}

RAS_BucketManager::~RAS_BucketManager()
{
  for (RAS_MaterialBucket *bucket : m_buckets[ALL_BUCKET]) {
    delete bucket;
  }
}

RAS_MaterialBucket *RAS_BucketManager::FindBucket(RAS_IPolyMaterial *material, bool &bucketCreated)
{
  bucketCreated = false;

  const auto found = m_bucketMap.find(material);
  if (found != m_bucketMap.end()) {
    return found->second;
  }

  RAS_MaterialBucket *bucket = new RAS_MaterialBucket(material);
  bucketCreated = true;

  // Used to free the bucket.
  m_buckets[ALL_BUCKET].push_back(bucket);
  m_bucketMap[material] = bucket;
  return bucket;
}

void RAS_BucketManager::ReleaseMaterials(RAS_IPolyMaterial *mat)
{
}

/* frees the bucket, only used when freeing scenes */
void RAS_BucketManager::RemoveMaterial(RAS_IPolyMaterial *mat)
{
  for (unsigned short i = 0; i < NUM_BUCKET_TYPE; ++i) {
    BucketList &buckets = m_buckets[i];
    for (BucketList::iterator it = buckets.begin(); it != buckets.end();) {
      RAS_MaterialBucket *bucket = *it;
      if (mat == bucket->GetPolyMaterial()) {
        it = buckets.erase(it);
        if (i == ALL_BUCKET) {
          m_bucketMap.erase(bucket->GetPolyMaterial());
          delete bucket;
        }
      }
      else {
        ++it;
      }
    }
  }
}

void RAS_BucketManager::MergeBucketManager(RAS_BucketManager *other)
{
  for (unsigned short i = 0; i < NUM_BUCKET_TYPE; ++i) {
    BucketList &buckets = m_buckets[i];
    BucketList &otherbuckets = other->m_buckets[i];
    buckets.insert(buckets.begin(), otherbuckets.begin(), otherbuckets.end());
    otherbuckets.clear();
  }

  for (const auto &item : other->m_bucketMap) {
    m_bucketMap[item.first] = item.second;
  }
  other->m_bucketMap.clear();
}
