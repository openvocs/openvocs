#!/usr/bin/env bash
#------------------------------------------------------------------------------
#
# Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#         http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# This file is part of the openvocs project. https://openvocs.org
#
#------------------------------------------------------------------------------
#
# Comprehensive description of this python script
#
# @author Michael J. Beer, DLR/GSOC
# @copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
# @date 2023-05-05
#
# @license Apache 2.0
# @version 1.0.0
#
# @status Development
#
#------------------------------------------------------------------------------

systemctl disable ov_cc_mixer.target
systemctl disable ov_cc_vad.service
systemctl disable ov_cc_merge.service
systemctl disable ov_cc_ice_proxy.service
systemctl disable ov_cc_vocs.service
systemctl disable ov_cc.service
systemctl disable openvocs.target

# the units of the packages, and the ones up to 4.5.4
rm -f /usr/lib/systemd/system/openvocs.target /usr/lib/systemd/system/ov_cc* \
    /etc/systemd/system/openvocs.target /etc/systemd/system/ov_*
systemctl daemon-reload

