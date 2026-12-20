#include "EvidenceLocker.hpp"

std::atomic<EvidenceLocker::DetectionCallback> EvidenceLocker::DetectionCallbackHandler(nullptr);

void EvidenceLocker::SetDetectionCallback(DetectionCallback callback)
{
	DetectionCallbackHandler.store(callback);
}

/*
	AddFlagged - adds `flag` to our flagged/detections list
	returns `true` if the flag was added, returns `false` if the flag is a duplicate (to prevent multiple repeat data pushes for the same thing)
*/
bool EvidenceLocker::AddFlagged(__in const DetectionFlags flag)
{
	bool added = false;
	{
		std::lock_guard<std::mutex> lock(this->EvidenceListMutex);
		if (std::find(this->FlaggedList.begin(), this->FlaggedList.end(), flag) == this->FlaggedList.end())
		{
			this->FlaggedList.push_back(flag);
			this->SentFlags[flag] = false;
			added = true;
		}
	}

	if (added)
	{
		DetectionCallback callback = DetectionCallbackHandler.load();
		if (callback != nullptr)
			callback(flag);
	}

	return added;
}

/*
	AddFlagged - adds `flag` to our flagged/detections list, along with `data` to our evidence list. evidence is additional data associated with a flag
	returns `true` if the flag was added, returns `false` if the flag is a duplicate (to prevent multiple repeat data pushes for the same thing)
*/
bool EvidenceLocker::AddFlagged(__in const DetectionFlags flag, __in const std::string& data, __in const DWORD pid)
{
	bool added = false;
	bool newFlag = false;
	{
		std::lock_guard<std::mutex> lock(this->EvidenceListMutex);
		const bool duplicateEvidence = std::find_if(
			this->EvidenceData.begin(), this->EvidenceData.end(),
			[&data](const Evidence& evidence) { return evidence.data == data; }) != this->EvidenceData.end();
		if (!duplicateEvidence)
		{
			newFlag = std::find(this->FlaggedList.begin(), this->FlaggedList.end(), flag) == this->FlaggedList.end();
			this->FlaggedList.push_back(flag);
			this->SentFlags[flag] = false;
			AddEvidence(flag, data, pid);
			added = true;
		}
	}

	if (newFlag)
	{
		DetectionCallback callback = DetectionCallbackHandler.load();
		if (callback != nullptr)
			callback(flag);
	}

	return added;
}

/*
	AddEvidence - Adds `data` to our evidence list for `flag` type. Evidence is any additional string data associated with a flag, such as a memory address, a module name, a python script, etc
	returns `true` if the flag was added, returns `false` if the flag is a duplicate (to prevent multiple repeat data pushes for the same thing)
*/
void EvidenceLocker::AddEvidence(__in const DetectionFlags flag, __in const std::string& data, __in const DWORD pid)
{
	Evidence evi;
	evi.type = flag;
	evi.data = data;
	evi.pid = pid;
	this->EvidenceData.push_back(evi);
	this->HasEvidenceData[flag] = true;
}

/*
	Record the detection locally and forward only its flag through the Klyro callback.
*/
bool EvidenceLocker::SendFlag(__in const DetectionFlags flag)
{
	AddFlagged(flag);
	return true;
}

/*
	Retain upstream evidence locally; the Klyro callback forwards only the flag.
*/
bool EvidenceLocker::FlagWithData(__in const DetectionFlags flag, __in const std::string& data, __in const DWORD pid, __in const bool ShouldMarkAsSent)
{
	(void)ShouldMarkAsSent;
	AddFlagged(flag, data, pid);
	return true;
}

/*
	The upstream transport is disabled; detection flags are forwarded by the callback.
*/
bool EvidenceLocker::PushAllEvidence()
{
	return true;
}