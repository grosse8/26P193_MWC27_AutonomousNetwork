import sys
import json
import os
from datetime import datetime
from synology_drive_api.drive import SynologyDrive
import argparse
import psutil
import shutil

MANIFEST_PATH = "_asset-manifest.json"

# returns all files
def list_recur(synd, root_folder):
	dirs = [] # store all found directories here
	files = [] # store all found files here
	
	try:
		# get the root folder
		data = synd.list_folder(root_folder)
		items = data["data"]["items"]
		# go through the root folder and check for files and directories
		for entry in items:
			if entry['type'] == "dir":
				dirs.append(entry["display_path"]) # add to directories
			elif entry['type'] == 'file':
				# append to files
				files.append({
					"path": entry["display_path"],
					"change_time": entry["change_time"],
					"modified_time": entry["modified_time"],
					"version_id": entry["version_id"],
					"size": entry["size"]
					})
	except Exception as e:
			print(f"Error listing folder '{root_folder}': {e}", file=sys.stderr)
			raise

	# recursively go through all found directories and append to files
	if len(dirs) > 0:
		for folder in dirs:
			files.extend(list_recur(synd, folder))
		
	return files
		
def compare_asset_manifest(drive_root_dir, files):
	manifest_path = MANIFEST_PATH

	# check if manifest exist if not create one
	if os.path.isfile(manifest_path):
		with open(manifest_path) as f:
			manifest = json.load(f)
	else:
		manifest = {}

	# update info about manifest
	manifest["updated_at"] = datetime.now().strftime("%Y%m%d_%H-%M-%S")
	manifest["local_root_dir"] = os.getcwd()
	manifest["drive_root_dir"] = drive_root_dir

	# reset warnings
	manifest["warnings"] = []

	# check if key files exist
	if "files" not in manifest:
		manifest["files"] = []

	new_files = [] # store all files which are updated in this list
	for file in files:
		included = False
		# go through manifest and check if was file is already downloaded 
		for manifest_file in manifest["files"]:
			if file['path'] == manifest_file['path']:
				# if manifest_file and file is identical break out of inner loop
				if file == manifest_file:
					included = True
					break
				else:
					included = False
		
		# check if file was deleted
		local_path = file['path'].replace(drive_root_dir + "/", "")
		if not os.path.isfile(local_path):
			included = False

		# add to new files if file was not included
		if not included:
			new_files.append(file)

	# save manifest with new info
	with open(manifest_path, 'w') as f:
			json.dump(manifest, f, indent=4)

	return new_files


def download_file(synd, drive_path, destination_path):

	# get the filename from the givven path
	file_name = drive_path.split('/')[-1]

	try:

		print(f"downloading File {drive_path} -> {destination_path}")
		# download the file
		file = synd.download_file(drive_path)

		# check if folder exists otherwise create the folder
		destination_dir = "/".join(destination_path.split("/")[0:-1])
		if not os.path.exists(destination_dir) and len(destination_dir) > 0:
			os.makedirs(destination_dir)

		# create the local path and save the file
		with open(destination_path, 'wb') as f:
			f.write(file.getvalue())

		print("success")
		print("------------------------")

	except Exception as e:
		print(f"Error Downloading folder '{drive_path}': {e}", file=sys.stderr)
		raise


def check_and_download_files(nas_host, username, password, folder_path, nas_port=None, https=True, otp_code=None, dsm_version=None):
	"""
	List files and subfolders in a shared folder (path) on Synology Drive.

	:param nas_host: host or IP of the Synology NAS (or drive domain alias)
	:param username: user name
	:param password: user password
	:param folder_path: path in the drive (e.g. '/SharedFolder/Subfolder')
	:param nas_port: optional custom port (if not default)
	:param https: whether to use https (default True)
	:param otp_code: for two-factor authentication (if needed)
	:param dsm_version: specify DSM version if needed (e.g. "7")
	:return: list of dicts describing entries
	"""
	# Using context manager to ensure session cleanup
	with SynologyDrive(
		username,
		password,
		nas_host,
		port=nas_port,
		https=https,
		otp_code=otp_code,
		dsm_version=dsm_version
	) as synd:
		
		files = list_recur(synd, folder_path)
		
		new_files = compare_asset_manifest(folder_path, files)

		manifest_path = MANIFEST_PATH 
		with open(manifest_path) as f: # get manifest once again
				manifest = json.load(f)

		# go through all new files, download and update manifest
		for file in new_files:
			available_ram = psutil.virtual_memory().available
			available_disk = shutil.disk_usage("/").free
			
			if available_ram < file['size']:
				print("available ram", available_ram)
				print(f"File {file['path']} is to large for RAM. Please download manualy!")
				manifest['warnings'].append({
											"file": file["path"],
											"issue": "not enought ram"
											})
			elif available_disk < file['size']:
				print("available disk", available_disk)
				print(f"File {file['path']} is to big for Storage. Please make some free space!")
				manifest['warnings'].append({
											"file": file["path"],
											"issue": "not enough strorage"
											})
			else:
				download_path = file['path']
				local_path = file['path'].replace(folder_path + "/", "")
				download_file(synd, download_path, local_path)
				manifest['files'].append(file)

		
		# save updated manifest
		with open(manifest_path, 'w') as f:
			json.dump(manifest, f, indent=4)



def main():
	# Parameters for Folder and Password
	parser = argparse.ArgumentParser()
	parser.add_argument('folder')
	parser.add_argument('password')	
	args = parser.parse_args()

	print(f"Sync {args.folder}")

	# Example usage — adjust these values
	nas_host = "mcp.grosse8.de"
	username = "g8driveuser"
	password = args.password
	folder_path = args.folder  # the root of your shared folder in Drive
	nas_port = 5001  # or e.g. 5001 if using non-default
	https = True
	otp_code = None  # if 2FA required, supply code

	check_and_download_files(nas_host, username, password, folder_path, nas_port, https, otp_code, dsm_version="7")

	print("------------------------")
	print("Finished Sync")
	print("See assets-manifest.json for more Info")

if __name__ == "__main__":
	main()